// SPDX-License-Identifier: AGPL-3.0-only
#include "ObsInstall.h"
#include <windows.h>
#include <shlobj.h>
#include <vector>

namespace kotoa {
namespace fs = std::filesystem;
namespace {
fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw{};
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw))) return {};
    fs::path result(raw);
    CoTaskMemFree(raw);
    return result;
}
unsigned version(const fs::path& path) {
    if (!path.is_absolute()) return 0;
    DWORD ignored{};
    const auto size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size || size > 4 * 1024 * 1024) return 0;
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return 0;
    VS_FIXEDFILEINFO* file{};
    UINT length{};
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&file), &length) || !file ||
        length < sizeof(*file) || file->dwSignature != VS_FFI_SIGNATURE)
        return 0;
    return HIWORD(file->dwFileVersionMS);
}
} // namespace

unsigned obsMajorVersion() {
    // Read version resources; never execute OBS or load its DLL here.
    constexpr auto exe = LR"(bin\64bit\obs64.exe)";
    for (DWORD view : {RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY}) {
        wchar_t location[2048]{};
        DWORD size = sizeof(location);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, LR"(SOFTWARE\OBS Studio)", nullptr, RRF_RT_REG_SZ | view,
                         nullptr, location, &size) == ERROR_SUCCESS)
            if (auto v = version(fs::path(location) / exe)) return v;
    }
    return version(knownFolder(FOLDERID_ProgramFiles) / L"obs-studio" / exe);
}

ObsInstall copyObsPlugin(const fs::path& package, const fs::path& plugins, unsigned major) noexcept {
    if (major < 32) return ObsInstall::unsupported;
    try {
        const auto source = package / L"obs" / L"kotoa-audio";
        const fs::path binary = LR"(bin\64bit\kotoa-audio.dll)";
        const fs::path readme = LR"(data\README.md)";
        if (!package.is_absolute() || !fs::is_regular_file(source / binary) ||
            !fs::is_regular_file(source / readme))
            return ObsInstall::incomplete;
        if (!plugins.is_absolute()) return ObsInstall::denied;
        fs::create_directories(plugins);
        const auto destination = plugins / L"kotoa-audio";
        if (fs::exists(destination)) return ObsInstall::exists;
        const auto temp = plugins / (L".kotoa-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                     std::to_wstring(GetTickCount64()) + L".tmp");
        const auto dll = major >= 33 ? binary.filename() : binary;
        if (!fs::create_directory(temp)) return ObsInstall::denied;
        try {
            fs::create_directories((temp / readme).parent_path());
            fs::create_directories((temp / dll).parent_path());
            fs::copy_file(source / readme, temp / readme);
            fs::copy_file(source / binary, temp / dll);
            // An existing plugin is never overwritten, including a race
            // with a second installer during the copy.
            if (MoveFileW(temp.c_str(), destination.c_str())) return ObsInstall::installed;
        } catch (const fs::filesystem_error&) {
        }
        std::error_code ec;
        for (const auto& item :
             {temp / dll, temp / readme, temp / L"data", temp / L"bin" / L"64bit", temp / L"bin", temp})
            fs::remove(item, ec);
        return fs::exists(destination) ? ObsInstall::exists : ObsInstall::denied;
    } catch (...) {
        return ObsInstall::denied;
    }
}

ObsInstall installObsPlugin(const fs::path& package) noexcept {
    try {
        const auto root = knownFolder(FOLDERID_ProgramData);
        if (root.empty()) return ObsInstall::denied;
        return copyObsPlugin(package, root / L"obs-studio" / L"plugins", obsMajorVersion());
    } catch (...) {
        return ObsInstall::denied;
    }
}

const char* obsInstallMessage(ObsInstall result) {
    switch (result) {
    case ObsInstall::installed:
        return "已安装。重新打开 OBS，在来源中添加「Kotoa 音频源」";
    case ObsInstall::unsupported:
        return "未找到标准安装的 OBS Studio 32 或更新版本，请查看插件目录中的说明";
    case ObsInstall::incomplete:
        return "缺少插件文件，请先解压完整桌面包";
    case ObsInstall::exists:
        return "已存在 kotoa-audio，未覆盖。升级方法见插件目录说明";
    default:
        return "无法写入 OBS 插件目录，请按目录内的说明手动安装";
    }
}
} // namespace kotoa
