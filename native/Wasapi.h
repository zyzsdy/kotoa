// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "ClockFifo.h"
#include <windows.h>
#include <audioclient.h>
#include <functional>
#include <stop_token>

namespace kotoa {
class Port;

// Interleaved little-endian PCM. WAVEFORMATEXTENSIBLE valid bits are
// left-aligned in the container, including 24-bit samples in 32 bits.
struct WasapiPcm {
    WAVEFORMATEXTENSIBLE wave{};
    unsigned bytes, valid;
    bool floating;
    WasapiPcm(unsigned rate, unsigned channels, unsigned bits, unsigned precision, bool ieee, bool extended);
    using Pair = ClockFifo::Pair;
    Pair read(const BYTE* frame) const noexcept;
    void write(BYTE* frame, Pair value) const noexcept;

  private:
    float decode(const BYTE* data) const noexcept;
    void encode(BYTE* data, float value) const noexcept;
};

// Activation is repeated after a driver alignment request. Tests supply an
// isolated in-memory audio client through the same boundary as IMMDevice.
using ActivateClient = std::function<HRESULT(IAudioClient**)>;
void runExclusiveWasapi(Port& port, std::stop_token stop, unsigned preferredChannels,
                        const ActivateClient& activate);
const char* exclusiveError(unsigned code) noexcept;
} // namespace kotoa
