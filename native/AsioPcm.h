// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Graph.h"
#include <windows.h>
#include <unknwn.h>
#include <juce_audio_devices/native/asio/iasiodrv.h>
#include <bit>
#include <cstring>

namespace kotoa {
// ASIO buffers are planar. Integer formats with fewer valid bits in a
// 32-bit container are right justified. Refuse DSD and unknown encodings.
class AsioPcm {
  public:
    explicit AsioPcm(long type) : little(type >= ASIOSTInt16LSB) {
        switch (type) {
        case ASIOSTInt16LSB:
        case ASIOSTInt16MSB:
            bytes = 2;
            bits = 16;
            break;
        case ASIOSTInt24LSB:
        case ASIOSTInt24MSB:
            bytes = 3;
            bits = 24;
            break;
        case ASIOSTInt32LSB:
        case ASIOSTInt32MSB:
            bits = 32;
            break;
        case ASIOSTInt32LSB16:
        case ASIOSTInt32MSB16:
            bits = 16;
            break;
        case ASIOSTInt32LSB18:
        case ASIOSTInt32MSB18:
            bits = 18;
            break;
        case ASIOSTInt32LSB20:
        case ASIOSTInt32MSB20:
            bits = 20;
            break;
        case ASIOSTInt32LSB24:
        case ASIOSTInt32MSB24:
            bits = 24;
            break;
        case ASIOSTFloat32LSB:
        case ASIOSTFloat32MSB:
            break;
        case ASIOSTFloat64LSB:
        case ASIOSTFloat64MSB:
            bytes = 8;
            break;
        default:
            throw GraphError("ASIO 驱动的采样格式不受支持");
        }
        if (bits) scale = double(1u << (bits - 1));
    }
    void clear(void* ptr, int frames) const noexcept { std::memset(ptr, 0, bytes * frames); }

    float read(const void* ptr, int frame) const noexcept {
        const auto* data = static_cast<const uint8_t*>(ptr) + frame * bytes;
        if (bits) {
            const uint32_t raw = uint32_t(load(data));
            const int shift = 32 - bits;
            return float((int32_t(raw << shift) >> shift) / scale);
        }
        const auto raw = load(data);
        const float value =
            bytes == 4 ? std::bit_cast<float>(uint32_t(raw)) : float(std::bit_cast<double>(raw));
        return std::isfinite(value) ? value : 0.f;
    }
    void write(void* ptr, int frame, float sample) const noexcept {
        auto* data = static_cast<uint8_t*>(ptr) + frame * bytes;
        const float x = std::isfinite(sample) ? std::clamp(sample, -1.f, 1.f) : 0.f;
        uint64_t value;
        if (bits) {
            value = uint32_t(int32_t(std::min(scale - 1., std::round(x * scale))));
        } else {
            value = bytes == 4 ? std::bit_cast<uint32_t>(x) : std::bit_cast<uint64_t>(double(x));
        }
        if (little) {
            std::memcpy(data, &value, bytes);
        } else {
            for (int i = 0; i < bytes; ++i) data[bytes - 1 - i] = uint8_t(value >> (8 * i));
        }
    }

  private:
    bool little;
    int bytes = 4, bits = 0;
    double scale = 1.;
    uint64_t load(const uint8_t* data) const noexcept {
        uint64_t value = 0;
        if (little) {
            std::memcpy(&value, data, bytes);
        } else {
            for (int i = 0; i < bytes; ++i) value = (value << 8) | data[i];
        }
        return value;
    }
};
} // namespace kotoa
