// SPDX-License-Identifier: AGPL-3.0-only
// Portable wire format and FIFO, shared with the non-kernel tests. No pointers,
// implicit platform-width fields or user-controlled sizes in bridge requests.
#pragma once

namespace kotoa::transport {
constexpr unsigned version = 0x4b540001;
constexpr unsigned ports = 4;
constexpr unsigned rate = 48000;
constexpr unsigned quantum = 240;
constexpr unsigned capacity = 4096;

struct Frame {
    short left, right;
};
struct Packet {
    unsigned protocol;
    unsigned enabled; // bits 0..3 = Play, 4..7 = Mic
    unsigned running;
    unsigned drops;
    Frame play[ports][quantum];
    Frame mic[ports][quantum];
};
static_assert(sizeof(Frame) == 4 && sizeof(Packet) == 7696);
constexpr unsigned exchange = (0x8230U << 16) | (3U << 14) | (0x800U << 2); // METHOD_BUFFERED

// Serialized by the caller. If a consumer stalls, discard the oldest frame
// rather than replaying seconds-old monitor audio on the next connection.
struct Queue {
    Frame frames[capacity];
    unsigned head, count, overruns, underruns;

    void clear() noexcept { head = count = overruns = underruns = 0; }
    void push(Frame sample) noexcept {
        if (count == capacity) {
            head = (head + 1) % capacity;
            --count;
            ++overruns;
        }
        frames[(head + count) % capacity] = sample;
        ++count;
    }
    Frame pop() noexcept {
        if (!count) {
            ++underruns;
            return {};
        }
        const auto sample = frames[head];
        head = (head + 1) % capacity;
        --count;
        return sample;
    }
};
} // namespace kotoa::transport
