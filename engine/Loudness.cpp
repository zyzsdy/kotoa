// SPDX-License-Identifier: AGPL-3.0-only
#include "Loudness.h"
#include <numbers>

namespace kotoa {
namespace {
// BS.1770 K weighting, b0 b1 b2 a1 a2. Bilinear coefficients for the
// engine's two bus rates. The RLB numerator stays unnormalised.
constexpr std::array<double, 5> shelf48{1.53512485958697, -2.69169618940638, 1.19839281085285,
                                        -1.69065929318241, .73248077421585};
constexpr std::array<double, 5> shelf44{1.53084123005035, -2.65097999515473, 1.16907907992159,
                                        -1.66365511325602, .71259542807323};
constexpr std::array<double, 5> rlb48{1, -2, 1, -1.99004745483398, .99007225036621};
constexpr std::array<double, 5> rlb44{1, -2, 1, -1.98916967362980, .98919903578704};
float lufs(double mean) noexcept {
    return mean > 0 ? std::max(-120.f, float(-.691 + 10 * std::log10(mean))) : -120.f;
}
} // namespace

double Loudness::Filter::step(double x, const std::array<double, 5>& c) noexcept {
    const double y = c[0] * x + z1;
    z1 = c[1] * x - c[3] * y + z2;
    z2 = c[2] * x - c[4] * y;
    return y;
}

Loudness::Loudness() {
    // 4x polyphase interpolation. Phase zero is the input sample. Prepare the
    // three fractional-delay Blackman-windowed sinc kernels off the audio thread.
    constexpr auto pi = std::numbers::pi;
    for (int p = 0; p < 3; ++p) {
        double dc = 0;
        for (int i = 0; i < taps; ++i) {
            const double x = pi * (i - (taps / 2 - 1) - .25 * (p + 1));
            const double window = .42 + .5 * std::cos(2 * x / taps) + .08 * std::cos(4 * x / taps);
            dc += phases[p][i] = float(window * std::sin(x) / x);
        }
        for (auto& weight : phases[p]) weight /= float(dc);
    }
}

void Loudness::reset(int rate, unsigned generation, bool available) noexcept {
    channels = {};
    energy = {};
    peaks = {};
    position = samples = 0;
    interval = rate / 10;
    sum = peak = 0;
    frame = {};
    frame.generation = generation;
    frame.available = available;
    publish();
}

void Loudness::process(const Block& block, int frames) noexcept {
    const auto& shelf = interval == 4800 ? shelf48 : shelf44;
    const auto& highPass = interval == 4800 ? rlb48 : rlb44;
    for (int i = 0; i < frames; ++i) {
        position = (position + taps - 1) % taps;
        for (int c = 0; c < 2; ++c) {
            auto& state = channels[c];
            const float x = std::isfinite(block[c][i]) ? block[c][i] : 0.f;
            const double y = state.highPass.step(state.shelf.step(x, shelf), highPass);
            sum += y * y;
            peak = std::max(peak, std::abs(x));
            auto* delay = state.delay.data() + position;
            delay[0] = delay[taps] = x;
            for (const auto& phase : phases) {
                float value = 0;
                for (int j = 0; j < taps; ++j) value += delay[j] * phase[j];
                peak = std::max(peak, std::abs(value));
            }
        }
        if (++samples == interval) finishInterval();
    }
}

void Loudness::finishInterval() noexcept {
    energy[frame.intervals % energy.size()] = sum / interval;
    peaks[frame.intervals % peaks.size()] = peak;
    ++frame.intervals;
    // Sum from scratch to avoid leaving a residual when loud blocks age out.
    double total = 0;
    for (int i = 1; i <= 30 && i <= frame.intervals; ++i) {
        total += energy[(frame.intervals - i) % energy.size()];
        if (i == 4) frame.momentary = lufs(total / 4);
        if (i == 30) frame.shortTerm = lufs(total / 30);
    }
    if (frame.intervals >= 30 && frame.intervals % 2 == 0) {
        frame.history[frame.head] = frame.shortTerm;
        frame.head = (frame.head + 1) % LoudnessFrame::capacity;
        frame.size = std::min(frame.size + 1, LoudnessFrame::capacity);
    }
    frame.truePeak = decibels(*std::max_element(peaks.begin(), peaks.end()));
    frame.maximum = std::max(frame.maximum, frame.truePeak);
    sum = peak = 0;
    samples = 0;
    publish();
}

void Loudness::publish() noexcept {
    snapshots.writable() = frame;
    snapshots.publish();
}
} // namespace kotoa
