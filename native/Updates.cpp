// SPDX-License-Identifier: AGPL-3.0-only
#include "Updates.h"
#include <windows.h>
#include <winhttp.h>
#include <array>
#include <charconv>
#include <memory>
#include <optional>
#include <string_view>

namespace kotoa {
namespace {
using Version = std::array<unsigned, 3>;
std::optional<Version> stableVersion(std::string_view tag) {
    if (tag.starts_with('v') || tag.starts_with('V')) tag.remove_prefix(1);
    const auto plus = tag.find('+');
    if (plus != tag.npos) {
        auto metadata = tag.substr(plus + 1);
        if (metadata.empty() || metadata.starts_with('.') || metadata.ends_with('.') ||
            metadata.find("..") != tag.npos ||
            metadata.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-.") !=
                tag.npos)
            return {};
        tag = tag.substr(0, plus);
    }
    Version result{};
    for (auto& part : result) {
        if (&part != &result.front()) {
            if (!tag.starts_with('.')) return {};
            tag.remove_prefix(1);
        }
        const auto [end, ec] = std::from_chars(tag.data(), tag.data() + tag.size(), part);
        if (ec != std::errc{} || (tag.starts_with('0') && end - tag.data() > 1)) return {};
        tag.remove_prefix(end - tag.data());
    }
    if (!tag.empty()) return {};
    return result;
}
using Handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
} // namespace

Release parseRelease(unsigned status, std::string location, const std::string& current) {
    if (status == 404) return {"unpublished"};
    if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
        return {status == 200 ? "invalid" : "failed"};
    constexpr std::string_view host = "https://github.com";
    constexpr std::string_view prefix = "/zyzsdy/kotoa/releases/tag/";
    if (location.starts_with(host)) location.erase(0, host.size());
    if (location == "/zyzsdy/kotoa/releases" || location == "/zyzsdy/kotoa/releases/") return {"unpublished"};
    if (!location.starts_with(prefix)) return {"invalid"};
    auto tag = location.substr(prefix.size());
    const auto plus = tag.find("%2B");
    if (plus != tag.npos) tag.replace(plus, 3, "+");
    auto latest = stableVersion(tag), installed = stableVersion(current);
    if (!latest || !installed) return {"invalid"};
    return {*latest > *installed ? "available" : "current", tag};
}

// Only read the GitHub HTML endpoint's redirect. Neither downloads nor
// arbitrary redirects are followed by the host.
Release checkRelease() {
    const Release failed{"failed"};
    Handle session(
        WinHttpOpen(L"Kotoa Update Check", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0),
        WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 5000, 5000, 5000, 8000)) return failed;
    Handle connection(WinHttpConnect(session.get(), L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0),
                      WinHttpCloseHandle);
    if (!connection) return failed;
    Handle request(WinHttpOpenRequest(connection.get(), L"GET", L"/zyzsdy/kotoa/releases/latest", nullptr,
                                      nullptr, nullptr, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH),
                   WinHttpCloseHandle);
    DWORD policy = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
    if (!request ||
        !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &policy, sizeof(policy)) ||
        !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr))
        return failed;
    DWORD code{}, size = sizeof(code);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr,
                             &code, &size, nullptr))
        return failed;
    wchar_t target[1024]{};
    size = sizeof(target);
    std::string location;
    if (WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_LOCATION, nullptr, target, &size, nullptr)) {
        for (const auto c : target) {
            if (!c) break;
            if (c > 127) return {"invalid"};
            location.push_back(char(c));
        }
    }
    return parseRelease(code, location, KOTOA_VERSION);
}
} // namespace kotoa
