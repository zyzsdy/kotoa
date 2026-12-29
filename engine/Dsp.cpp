// SPDX-License-Identifier: AGPL-3.0-only
#include "Dsp.h"
#include <numbers>
#include <numeric>

namespace kotoa {
Converter::Bank Converter::makeBank(int from, int to) {
    const auto count = to / std::gcd(from, to);
    const double cutoff = .94 * std::min(1., double(to) / from);
    constexpr double pi = std::numbers::pi;
    Bank result(count);
    for (int p = 0; p < count; ++p) {
        const double frac = double(p) / count;
        double sum = 0;
        for (int k = 0; k < taps; ++k) {
            const double x = k + frac - taps / 2;
            const double a = 2.0 * pi * x / taps;
            const double w = .42 + .5 * std::cos(a) + .08 * std::cos(2 * a);
            const double s = x == 0 ? cutoff : std::sin(pi * x * cutoff) / (pi * x);
            sum += result[p][k] = float(w * s);
        }
        for (auto& c : result[p]) c = float(c / sum);
    }
    return result;
}

Converter::Converter(int source, int target) : from(source), to(target) {
    if (source == target) return;
    static const Bank down = makeBank(48000, 44100), up = makeBank(44100, 48000);
    bank = source > target ? &down : &up;
}

void Converter::add(const Block& in, int n, Block& out, int m, int channels, std::uint64_t tick) noexcept {
    if (!bank) {
        for (int i = 0; i < n; ++i) {
            const float l = in[0][i], r = in[1][i];
            out[0][i] += channels == 1 ? .5f * (l + r) : l;
            out[1][i] += channels == 1 ? .5f * (l + r) : r;
        }
        return;
    }
    // Keep a contiguous past+present window so the inner loop can be vectorised.
    constexpr int past = taps + 4;
    std::array<std::array<float, maxBlock + past>, 2> window;
    for (int c = 0; c < 2; ++c) {
        std::copy_n(history[c].data(), past, window[c].data());
        std::copy_n(in[c].data(), n, window[c].data() + past);
        std::copy_n(window[c].data() + n, past, history[c].data());
    }
    const auto start = frameAt(tick, from);
    const auto first = frameAt(tick, to);
    const int divisor = std::gcd(from, to);
    for (int i = 0; i < m; ++i) {
        const auto pos = (first + i) * from;
        const int end = past - 2 + int(std::int64_t(pos / to) - std::int64_t(start));
        const auto& weights = (*bank)[pos % to / divisor];
        float l = 0, r = 0;
        for (int j = 0; j < taps; ++j) {
            l += window[0][end - j] * weights[j];
            r += window[1][end - j] * weights[j];
        }
        out[0][i] += channels == 1 ? .5f * (l + r) : l;
        out[1][i] += channels == 1 ? .5f * (l + r) : r;
    }
}

namespace {
class Stock final : public Effect {
  public:
    enum Mode { gate, eq, duck, limiter, width };
    Stock(Mode m, int rate)
        : mode(m), attack(1.f - std::exp(-1.f / (.005f * rate))),
          release(1.f - std::exp(-1.f / (.16f * rate))),
          hp(std::exp(-2.f * std::numbers::pi_v<float> * 80.f / rate)) {}

    void process(Block& io, int n, std::span<Auxiliary> aux) noexcept override {
        const Block& key = mode == duck && !aux.empty() && aux[0].connected ? aux[0].buffer : io;
        for (int i = 0; i < n; ++i) {
            float& l = io[0][i];
            float& r = io[1][i];
            if (mode == eq) {
                for (int c = 0; c < 2; ++c) {
                    float& x = io[c][i];
                    const float y = hp * (out[c] + x - prev[c]);
                    prev[c] = x;
                    x = out[c] = y;
                }
            } else if (mode == limiter) {
                const float g = .89125f / std::max({.89125f, std::abs(l), std::abs(r)});
                l *= g;
                r *= g;
            } else if (mode == width) {
                const float side = (l - r) * .1f;
                l += side;
                r -= side;
            } else {
                const float peak = std::max(std::abs(key[0][i]), std::abs(key[1][i]));
                envelope += (peak - envelope) * (peak > envelope ? attack : release);
                const float control = mode == gate ? (envelope > .005f ? 1.f : 0.f)
                                                   : std::clamp(.075f / std::max(.075f, envelope), .16f, 1.f);
                amount += (control - amount) * (control < amount && mode == gate ? release : attack);
                l *= amount;
                r *= amount;
            }
        }
    }
    float reduction() const noexcept override { return mode == duck ? decibels(amount) : 0.f; }

  private:
    Mode mode;
    float attack, release, hp, prev[2]{}, out[2]{}, envelope = 0, amount = 1;
};
} // namespace

std::unique_ptr<Effect> builtin(Slot& slot, int rate, int channels) {
    Stock::Mode mode;
    if (slot.type == "gate")
        mode = Stock::gate;
    else if (slot.type == "eq")
        mode = Stock::eq;
    else if (slot.type == "duck")
        mode = Stock::duck;
    else if (slot.type == "limit")
        mode = Stock::limiter;
    else if (slot.type == "width") {
        if (channels != 2) {
            slot.error = "仅支持立体声";
            return {};
        }
        mode = Stock::width;
    } else {
        slot.error = "缺失插件";
        return {};
    }
    return std::make_unique<Stock>(mode, rate);
}

void Meter::measure(const Block& block, int count, float gr) noexcept {
    if (!count) return;
    for (int c = 0; c < 2; ++c) {
        float max = 0, sum = 0;
        for (int i = 0; i < count; ++i) {
            const auto sample = block[c][i];
            max = std::max(max, std::abs(sample));
            sum += sample * sample;
        }
        if (max >= 1.f) clip.store(true, std::memory_order_relaxed);
        auto old = peak[c].load(std::memory_order_relaxed);
        while (old < max && !peak[c].compare_exchange_weak(old, max, std::memory_order_relaxed)) {
        }
        rms[c].store(std::sqrt(sum / count), std::memory_order_relaxed);
    }
    reduction.store(gr, std::memory_order_relaxed);
}

} // namespace kotoa
