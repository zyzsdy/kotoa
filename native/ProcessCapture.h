// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <audioclient.h>
#include <cstdint>
#include <stop_token>
#include <string>
#include <vector>

namespace kotoa {
struct AppTarget {
    std::wstring image;
    DWORD pid{};
    uint64_t created{};
    bool playing{};
};
std::vector<AppTarget> discoverApps();
AppTarget describeApp(DWORD pid);
bool supportsAppAudio() noexcept;
HRESULT activateApp(DWORD pid, IAudioClient** client, std::stop_token stop);
} // namespace kotoa
