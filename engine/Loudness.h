// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Dsp.h"

namespace kotoa {
struct LoudnessFrame {
    static constexpr int capacity = 300; // One minute at 5 Hz.
    std::array<float, capacity> history{};
    int head = 0, size = 0;
    float momentary = -120, shortTerm = -120, truePeak = -120, maximum = -120;
    std::uint64_t intervals = 0; // Completed 100 ms blocks, including silence.
    unsigned generation = 0;
    bool available = false;
};

// One stereo post-fader bus or the final stereo endpoint buffer. No allocation
// or timer dependency. The render thread owns all filter and window state.
class Loudness {
  public:
    Loudness();
    void reset(int rate, unsigned generation, bool available) noexcept;
    void process(const Block&, int frames) noexcept;
    const LoudnessFrame& read() noexcept { return snapshots.read(); }

  private:
    struct Filter {
        double z1 = 0, z2 = 0;
        double step(double x, const std::array<double, 5>& coefficients) noexcept;
    };
    static constexpr int taps = 32;
    struct ChannelState {
        Filter shelf, highPass;
        std::array<float, 2 * taps> delay{};
    };
    std::array<ChannelState, 2> channels{};
    std::array<std::array<float, taps>, 3> phases{};
    std::array<double, 30> energy{};
    std::array<float, 10> peaks{};
    int position = 0, samples = 0, interval = clockRate / 10;
    double sum = 0;
    float peak = 0;
    LoudnessFrame frame;
    ControlExchange<LoudnessFrame> snapshots;
    void finishInterval() noexcept;
    void publish() noexcept;
};
} // namespace kotoa
