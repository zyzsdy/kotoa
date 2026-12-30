// SPDX-License-Identifier: AGPL-3.0-only
#include "Dsp.h"
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace kotoa {
StereoMatrix StereoMatrix::channels(ChannelMode mode) noexcept {
    switch (mode) {
    case ChannelMode::sum:
        return {.5f, .5f, .5f, .5f};
    case ChannelMode::left:
        return {1, 0, 1, 0};
    case ChannelMode::right:
        return {0, 1, 0, 1};
    default:
        return {};
    }
}

StereoMatrix StereoMatrix::mixer(float pan, float width, bool swap, bool invert) noexcept {
    // Keep mid at unity. Swapping L/R is equivalent to negating side.
    const float side = (1.f - width / 100.f) * (swap ? -1.f : 1.f);
    const float same = .5f * (1.f + side), cross = .5f * (1.f - side);
    const float sign = invert ? -1.f : 1.f;
    const float l = sign * (1.f - std::max(0.f, pan / 100.f));
    const float r = sign * (1.f + std::min(0.f, pan / 100.f));
    return {l * same, l * cross, r * cross, r * same};
}

void StereoControl::apply(Block& block, int n, StereoMatrix m, int fade) noexcept {
    ll.set(m.ll, fade);
    lr.set(m.lr, fade);
    rl.set(m.rl, fade);
    rr.set(m.rr, fade);
    if (!ll.left && !lr.left && !rl.left && !rr.left && m.ll == 1 && m.rr == 1 && m.lr == 0 && m.rl == 0)
        return;
    for (int i = 0; i < n; ++i) {
        const float l = block[0][i], r = block[1][i];
        block[0][i] = ll.next() * l + lr.next() * r;
        block[1][i] = rl.next() * l + rr.next() * r;
    }
}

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
    // All rate changes pass through the graph clock. Keep filter tables
    // separate for both directions, including high-rate integer ratios.
    static constexpr int rates[]{44100, 88200, 96000, 176400, 192000};
    static const auto tables = [] {
        std::array<std::array<Bank, 2>, std::size(rates)> result;
        for (size_t i = 0; i < std::size(rates); ++i) {
            result[i][0] = makeBank(rates[i], clockRate);
            result[i][1] = makeBank(clockRate, rates[i]);
        }
        return result;
    }();
    for (size_t i = 0; i < std::size(rates); ++i) {
        if (source == rates[i] && target == clockRate) bank = &tables[i][0];
        if (target == rates[i] && source == clockRate) bank = &tables[i][1];
    }
    if (!bank) throw std::invalid_argument("Unsupported sample rate conversion");
}

void Converter::add(const Block& in, int n, Block& out, int m, int channels, std::uint64_t tick) noexcept {
    addAt(in, n, out, m, channels, frameAt(tick, from), frameAt(tick, to));
}
void Converter::addAt(const Block& in, int n, Block& out, int m, int channels, std::uint64_t start,
                      std::uint64_t first) noexcept {
    if (!bank) {
        for (int i = 0; i < n; ++i) {
            const float l = in[0][i], r = in[1][i];
            out[0][i] += channels == 1 ? .5f * (l + r) : l;
            out[1][i] += channels == 1 ? .5f * (l + r) : r;
        }
        return;
    }
    // Keep a contiguous past+present window so the inner loop can be vectorised.
    std::array<std::array<float, maxBlock + past>, 2> window;
    for (int c = 0; c < 2; ++c) {
        std::copy_n(history[c].data(), past, window[c].data());
        std::copy_n(in[c].data(), n, window[c].data() + past);
        std::copy_n(window[c].data() + n, past, history[c].data());
    }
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

static void recordPeak(std::atomic<float>& peak, float value) noexcept {
    auto old = peak.load(std::memory_order_relaxed);
    while (old < value && !peak.compare_exchange_weak(old, value, std::memory_order_relaxed)) {
    }
}

void Meter::measureInput(const Block& block, int count) noexcept {
    for (int c = 0; c < 2; ++c) {
        float level = 0;
        for (int i = 0; i < count; ++i) level = std::max(level, std::abs(block[c][i]));
        recordPeak(inputPeak[c], level);
    }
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
        recordPeak(peak[c], max);
        rms[c].store(std::sqrt(sum / count), std::memory_order_relaxed);
    }
    reduction.store(gr, std::memory_order_relaxed);
}

} // namespace kotoa
