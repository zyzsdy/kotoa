// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Dsp.h"

namespace kotoa {
// One producer, one consumer. The consumer changes the read rate slightly
// to compensate clock mismatch without ever blocking either callback.
class ClockFifo {
  public:
    explicit ClockFifo(const std::atomic<unsigned>* burst = nullptr) : renderBurst(burst) {}
    struct Pair {
        float l, r;
    };
    static constexpr unsigned capacity = 8192;
    std::atomic<unsigned> errors{};
    std::atomic<unsigned> underruns{}, overruns{}, discontinuities{};
    std::atomic<int> correction{};
    // A device callback can deliver several 5 ms engine blocks at once.
    // Preserve at least two such periods for bursty shared-mode endpoints.
    void setPeriod(unsigned frames) noexcept {
        // With 480-frame writes and 240-frame reads the first two
        // observations after priming are 1440 and 1200 frames. Their mean,
        // not the threshold rounded up to a whole packet, is the set point.
        reserve.store(std::clamp(frames * 5 / 2, 720u, 3072u), std::memory_order_relaxed);
    }
    void markDiscontinuity() noexcept {
        // Producer only. Mark the exact packet boundary rather than fading
        // the older samples still queued in front of it.
        ++span;
        ++discontinuities;
        ++errors;
    }
    unsigned fill() const noexcept {
        const auto head = read.load(std::memory_order_acquire);
        return std::min(capacity, write.load(std::memory_order_acquire) - head);
    }
    void push(const Pair* source, unsigned count) noexcept {
        unsigned at = write.load(std::memory_order_relaxed);
        const unsigned free = capacity - (at - read.load(std::memory_order_acquire));
        const bool clipped = count > free;
        if (clipped) {
            ++overruns;
            ++errors;
            count = free;
        }
        for (unsigned i = 0; i < count; ++i) {
            data[(at + i) % capacity] = source[i];
            spans[(at + i) % capacity] = span;
        }
        if (clipped) ++span;
        write.store(at + count, std::memory_order_release);
    }
    void take(Pair* dest, unsigned count, double ratio = 1.) noexcept {
        const auto last = write.load(std::memory_order_acquire);
        auto at = read.load(std::memory_order_relaxed);
        const auto available = last - at;
        // A hardware-clocked render can service several graph slices in
        // a single burst. Keep enough queued across independent endpoints
        // to bridge that whole period plus one 10 ms device packet.
        const auto burst = renderBurst ? renderBurst->load(std::memory_order_relaxed) : 0u;
        const auto margin = std::min(3072u, burst + clockRate / 100u);
        const auto headroom = std::max(reserve.load(std::memory_order_relaxed), margin);
        const int target = int(headroom) + int(count * ratio * .5);
        if (!started) {
            if (int(available) < target) {
                std::fill_n(dest, count, Pair{});
                return;
            }
            started = true;
            average = float(target);
            if (recovering) beginFade();
            recovering = false;
        }
        // Priming can overshoot the target by a complete burst rounded
        // up to the producer's next packet boundary.
        if (available > std::max(4096u, unsigned(target) + std::max(2048u, margin))) {
            at = last - target;
            phase = 0;
            average = float(target);
            beginFade();
            ++overruns;
            ++errors;
        }
        average += .01f * (float(last - at) - average);
        const float ppm = std::clamp((average - target) * 2.5f, -1500.f, 1500.f);
        correction.store(int(ppm), std::memory_order_relaxed);
        const double step = ratio * (1.0 + ppm * .000001);
        const unsigned endGuard = unsigned(step) + 1;
        // If a shortage would leave just one or two samples at the tail,
        // start the fade before the last usable sample, not after it.
        const unsigned remaining = last - at;
        const auto usable =
            remaining <= endGuard ? 0u : unsigned(std::ceil((remaining - endGuard - phase) / step));
        const bool fadeTail = usable < count && usable >= ramp;
        for (unsigned i = 0; i < count; ++i) {
            if (last - at <= endGuard) {
                ++underruns;
                ++errors;
                // Avoid a full-scale step to silence, even if we run dry
                // exactly on a block boundary. Never reuse stale speech.
                const auto tail = std::min(ramp, count - i);
                for (unsigned j = 0; j < tail; ++j) {
                    const float g = float(tail - j - 1) / tail;
                    dest[i + j] = {previous.l * g, previous.r * g};
                }
                std::fill(dest + i + tail, dest + count, Pair{});
                previous = {};
                recovering = true;
                spanValid = false;
                started = false;
                correction.store(0, std::memory_order_relaxed);
                phase = 0;
                at = last;
                break;
            }
            const auto here = at % capacity, next = (at + 1) % capacity;
            const auto a = data[here], b = data[next];
            if (spanValid && spans[here] != lastSpan) beginFade();
            spanValid = true;
            lastSpan = spans[here];
            const float f = lastSpan == spans[next] ? float(phase) : 0.f;
            dest[i] = {a.l + (b.l - a.l) * f, a.r + (b.r - a.r) * f};
            if (fade) {
                const float g = float(ramp - --fade) / ramp;
                dest[i] = {origin.l + (dest[i].l - origin.l) * g, origin.r + (dest[i].r - origin.r) * g};
            }
            if (fadeTail && i + ramp >= usable) {
                const float g = i + 1 >= usable ? 0.f : float(usable - i - 1) / ramp;
                dest[i].l *= g;
                dest[i].r *= g;
            }
            previous = dest[i];
            phase += step;
            const auto consumed = unsigned(phase);
            at += consumed;
            phase -= consumed;
        }
        read.store(at, std::memory_order_release);
    }
    // Called by the consumer only, e.g. after emergency mute.
    void discard() noexcept {
        read.store(write.load(std::memory_order_acquire), std::memory_order_release);
        started = false;
        recovering = false;
        spanValid = false;
        previous = {};
        fade = 0;
        phase = 0;
        correction.store(0);
    }

  private:
    const std::atomic<unsigned>* const renderBurst;
    alignas(64) std::atomic<unsigned> write{};
    alignas(64) std::atomic<unsigned> read{};
    std::array<Pair, capacity> data{};
    std::array<unsigned char, capacity> spans{};
    unsigned char span{}, lastSpan{};
    bool spanValid{};
    static constexpr unsigned ramp = 96;
    std::atomic<unsigned> reserve{720};
    Pair previous{}, origin{};
    void beginFade() noexcept {
        origin = previous;
        fade = ramp;
    }
    unsigned fade = 0;
    bool recovering = false;
    double phase = 0;
    float average = 0;
    bool started = false;
};
} // namespace kotoa
