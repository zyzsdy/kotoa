// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Transport.h"

namespace kotoa::transport {
// All calls for one channel must be serialized. No path implicitly connects
// a playback channel to a microphone, even when their slot numbers match.
struct Channel {
    Queue fifo;
    bool active;
    bool attached;
    bool primed;
    unsigned long long lastExchange;

    void reset() noexcept {
        fifo.clear();
        primed = false;
    }
    void setActive(bool value) noexcept {
        active = value;
        reset();
    }
    void disconnect() noexcept {
        attached = false;
        reset();
        lastExchange = 0;
    }
    void transfer(Packet& p, unsigned index, unsigned long long now) noexcept {
        if (index >= ports * 2) return;
        const unsigned flag = 1u << index;
        if (active) p.running |= flag;
        if (!(p.enabled & flag) || now - lastExchange > 1000000) disconnect(); // 100 ms, 100 ns units
        lastExchange = now;
        attached = (p.enabled & flag) != 0;
        for (unsigned j = 0; j < quantum; ++j) {
            if (index < ports) {
                p.play[index][j] = active && attached ? consume() : Frame{};
            } else if (active && attached) {
                fifo.push(p.mic[index - ports][j]);
            }
        }
        p.drops += fifo.overruns + fifo.underruns;
    }
    void playback(Frame sample) noexcept {
        if (active && attached) fifo.push(sample);
    }
    Frame capture() noexcept { return active && attached ? consume() : Frame{}; }

  private:
    Frame consume() noexcept {
        if (!primed && fifo.count < 2 * quantum) return {};
        primed = true;
        if (!fifo.count) primed = false;
        return fifo.pop();
    }
};
} // namespace kotoa::transport
