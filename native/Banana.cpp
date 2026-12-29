// SPDX-License-Identifier: AGPL-3.0-only
#include "Banana.h"
#include "Devices.h"
#include <windows.h>
#include <filesystem>

namespace kotoa {
namespace {
std::wstring remotePath() {
    constexpr auto key =
        LR"(SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VB:Voicemeeter {17359A74-1236-5467})";
    for (DWORD view : {RRF_SUBKEY_WOW6432KEY, RRF_SUBKEY_WOW6464KEY}) {
        wchar_t value[2048]{};
        DWORD size = sizeof(value);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"UninstallString", RRF_RT_REG_SZ | view, nullptr, value,
                         &size) != ERROR_SUCCESS)
            continue;
        std::wstring exe(value);
        if (exe.starts_with(L'"')) exe = exe.substr(1, exe.find(L'"', 1) - 1);
        std::filesystem::path path(exe);
        if (!path.is_absolute()) continue;
        auto dll = path.parent_path() / L"VoicemeeterRemote64.dll";
        if (GetFileAttributesW(dll.c_str()) != INVALID_FILE_ATTRIBUTES) return dll.wstring();
    }
    return {};
}

using Simple = long(WINAPI*)();
using Callback = long(WINAPI*)(void*, long, void*, long);
struct Remote {
    HMODULE library{};
    Simple login{}, logout{}, dirty{}, start{}, stop{}, release{};
    long(WINAPI* launch)(long){};
    long(WINAPI* type)(long*){};
    long(WINAPI* subscribe)(long, Callback, void*, char*){};
    bool logged{}, registered{}, streaming{};
    template <class Fn> bool find(Fn& fn, const char* symbol) {
        fn = reinterpret_cast<Fn>(GetProcAddress(library, symbol));
        return fn != nullptr;
    }
    bool load(const std::wstring& dll) {
        if (!std::filesystem::path(dll).is_absolute()) return false;
        library = LoadLibraryExW(dll.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        return library && find(login, "VBVMR_Login") && find(logout, "VBVMR_Logout") &&
               find(dirty, "VBVMR_IsParametersDirty") && find(launch, "VBVMR_RunVoicemeeter") &&
               find(type, "VBVMR_GetVoicemeeterType") && find(subscribe, "VBVMR_AudioCallbackRegister") &&
               find(start, "VBVMR_AudioCallbackStart") && find(stop, "VBVMR_AudioCallbackStop") &&
               find(release, "VBVMR_AudioCallbackUnregister");
    }
    ~Remote() {
        if (streaming) stop();
        if (registered) release();
        if (logged) logout();
        if (library) FreeLibrary(library);
    }
};
} // namespace

bool bananaInstalled() {
    return !remotePath().empty();
}

const char* bananaMessage(int code) {
    switch (code) {
    case 1:
        return "连接失败 · 找不到完整的 Voicemeeter Remote x64 接口";
    case 2:
        return "连接失败 · Remote API 登录失败或连接数已满";
    case 3:
        return "连接失败 · 请检查 Banana 是否已安装并正常运行";
    case 4:
        return "连接失败 · 请退出其他版本的 Voicemeeter 后重试";
    case 5:
        return "连接失败 · MAIN 音频回调已被其他程序占用";
    case 6:
        return "连接失败 · Banana 音频引擎未响应或已断开";
    default:
        return "连接失败 · Banana 需使用标准 I/O 布局和 44.1 或 48 kHz";
    }
}

long __stdcall BananaAudio::callback(void* user, long command, void* data, long) noexcept {
    auto& ctx = *static_cast<BananaAudio*>(user);
    if (command == 3) ctx.formatError = true; // VBVMR_CBCOMMAND_CHANGE requires restarting the stream.
    if (command == 20 && data) ctx.process(*static_cast<BananaBuffers*>(data));
    return 0;
}

void BananaAudio::process(BananaBuffers& io) noexcept {
    if (io.outputs != 40 || io.inputs != 62 || io.frames < 1 || io.frames > 8192) {
        formatError = true;
        return;
    }
    // Preserve A1..A3, take exclusive ownership of B1 and B2 for this
    // session. A guarded, unused or muted bus must never leak Banana's mix.
    for (int c = 0; c < 40; ++c) {
        if (!io.write[c]) continue;
        if (c < 24 && io.read[22 + c]) {
            if (io.read[22 + c] != io.write[c]) std::copy_n(io.read[22 + c], io.frames, io.write[c]);
        } else
            std::fill_n(io.write[c], io.frames, 0.f);
    }
    if (formatError || (io.rate != 44100 && io.rate != 48000) || io.frames > 2048 ||
        (previousRate && previousRate != io.rate)) {
        formatError = true;
        return;
    }
    for (const int i : {0, 1}) {
        const int in = 6 + i * 8, out = 24 + i * 8;
        if (!io.read[in] || !io.read[in + 1] || !io.write[out] || !io.write[out + 1]) {
            formatError = true;
            return;
        }
    }
    previousRate = io.rate;
    for (const int i : {0, 1}) {
        const int in = 6 + i * 8, out = 24 + i * 8;
        auto& play = *ports[i];
        auto& mic = *ports[i + 4];
        play.inputRate.store(io.rate, std::memory_order_relaxed);
        play.fifo.setPeriod(io.frames);
        mic.fifo.setPeriod(unsigned(io.frames * clockRate / io.rate));
        const bool read = play.ready;
        const bool write = mic.ready && !panic;
        play.running = read;
        mic.running = mic.ready.load();
        if (mic.flushOutput.exchange(false) || !write) mic.fifo.discard();
        ClockFifo::Pair chunk[transport::quantum];
        for (long offset = 0; offset < io.frames; offset += transport::quantum) {
            const unsigned n = std::min(unsigned(io.frames - offset), transport::quantum);
            if (read) {
                for (unsigned j = 0; j < n; ++j)
                    chunk[j] = {io.read[in][offset + j], io.read[in + 1][offset + j]};
                play.fifo.push(chunk, n);
            }
            if (write) {
                mic.fifo.take(chunk, n, double(clockRate) / io.rate);
                for (unsigned j = 0; j < n; ++j) {
                    io.write[out][offset + j] = chunk[j].l;
                    io.write[out + 1][offset + j] = chunk[j].r;
                }
            }
        }
    }
    ++beats;
}

int runBananaClient(std::stop_token token, const std::wstring& installedDll, BananaAudio& audio,
                    std::atomic<bool>& launching, std::atomic<bool>& connected) {
    struct Connection {
        std::atomic<bool>& opening;
        std::atomic<bool>& online;
        ~Connection() {
            opening = false;
            online = false;
        }
    } connection{launching, connected};
    Remote api;
    if (!api.load(installedDll)) return 1;
    if (token.stop_requested()) return 0;
    auto result = api.login();
    if (result < 0) return 2;
    api.logged = true;
    if (result == 1 && !token.stop_requested() && api.launch(2) < 0) return 3;
    long type = 0;
    for (int i = 0; i < 120 && !token.stop_requested(); ++i) {
        if (api.dirty() >= 0 && api.type(&type) == 0 && type) break;
        type = 0;
        Sleep(50);
    }
    if (token.stop_requested()) return 0;
    if (!type) return 3;
    if (type != 2) return 4;
    char name[64] = "Kotoa";
    if (api.subscribe(4, BananaAudio::callback, &audio, name) != 0) return 5;
    api.registered = true;
    if (api.start() != 0) return 6;
    api.streaming = true;
    unsigned previous{}, quiet{};
    while (!token.stop_requested()) {
        Sleep(50);
        if (audio.formatError) return 7;
        const auto current = audio.beats.load();
        if (current != previous) {
            launching = false;
            connected = true;
            quiet = 0;
        } else if (++quiet > (previous ? 20u : 100u))
            return 6;
        previous = current;
        if (api.dirty() < 0 || api.type(&type) != 0 || type != 2) return 6;
    }
    return 0;
}

void Devices::runBanana(std::stop_token token) {
    BananaAudio audio{virtuals, panic};
    int fault = 1;
    try {
        fault = runBananaClient(token, remotePath(), audio, launching, connected);
    } catch (...) {
    }
    launching = false;
    connected = false;
    if (fault && !token.stop_requested()) {
        bananaError = fault;
        for (auto& port : virtuals) {
            if (port->ready.exchange(false)) port->failed = true;
            port->running = false;
        }
        bridgeFailed = true;
    }
}
} // namespace kotoa
