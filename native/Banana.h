// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <atomic>
#include <memory>
#include <stop_token>
#include <string>

namespace kotoa {
class Port;
bool bananaInstalled();
const char* bananaMessage(int code);

// Binary layout documented by VB-Audio Remote API, Audio Callback Buffers.
// MAIN's read side includes strips and buses, its write side only buses.
struct BananaBuffers {
    long rate, frames, inputs, outputs;
    float* read[128];
    float* write[128];
};
struct BananaAudio {
    const std::array<std::shared_ptr<Port>, 8>& ports;
    std::atomic<bool>& panic;
    std::atomic<unsigned> beats{};
    std::atomic<bool> formatError{};
    long previousRate{};
    void process(BananaBuffers& buffers) noexcept;
    static long __stdcall callback(void* user, long command, void* data, long extra) noexcept;
};
int runBananaClient(std::stop_token, const std::wstring& installedDll, BananaAudio&,
                    std::atomic<bool>& launching, std::atomic<bool>& connected);
} // namespace kotoa
