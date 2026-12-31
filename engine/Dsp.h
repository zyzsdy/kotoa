// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace kotoa {
using Id = std::string;
constexpr int clockRate = 48000;
constexpr int maxBlock = 512;
constexpr int fadeFrames = clockRate / 100;
using Channel = std::array<float, maxBlock>;

struct Block {
    std::array<Channel, 2> data{};
    Channel& operator[](int c) noexcept { return data[c]; }
    const Channel& operator[](int c) const noexcept { return data[c]; }
    void clear(int frames) noexcept {
        for (auto& channel : data) std::fill_n(channel.data(), frames, 0.f);
    }
};

inline float gain(float db) noexcept {
    return db <= -60 ? 0.f : std::pow(10.f, db / 20.f);
}
inline float decibels(float x) noexcept {
    return x > 1.e-6f ? 20.f * std::log10(x) : -120.f;
}

// Integration over a common 48 kHz timeline. Never round each block in isolation.
inline std::uint64_t frameAt(std::uint64_t tick, int rate) noexcept {
    return tick * rate / clockRate;
}

// Publish a complete edit at a block boundary. One control writer and one
// render reader each exclusively own a snapshot. The third slot is exchanged,
// so rapid edits never make the callback wait. Fill the entire writable slot.
template <class T> class ControlExchange {
  public:
    T& writable() noexcept { return slots[writer]; }
    void publish() noexcept { writer = pending.exchange(writer | dirty, std::memory_order_acq_rel) & ~dirty; }
    const T& read() noexcept {
        if (pending.load(std::memory_order_acquire) & dirty)
            reader = pending.exchange(reader, std::memory_order_acq_rel) & ~dirty;
        return slots[reader];
    }

  private:
    static constexpr unsigned dirty = 4;
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    T slots[3]{};
    unsigned writer = 1, reader = 2;
    std::atomic<unsigned> pending{0};
};

struct Ramp {
    float value = 0.f, target = 0.f, delta = 0.f;
    int left = 0;
    explicit Ramp(float initial = 0.f) : value(initial), target(initial) {}
    void set(float end, int length) noexcept {
        if (end == target) return;
        target = end;
        left = length;
        delta = (target - value) / static_cast<float>(length);
    }
    float next() noexcept {
        if (left > 0) {
            if (--left == 0)
                value = target;
            else
                value += delta;
        }
        return value;
    }
};

enum class ChannelMode { automatic, sum, left, right };
struct StereoMatrix {
    float ll = 1, lr = 0, rl = 0, rr = 1;
    static StereoMatrix channels(ChannelMode mode) noexcept;
    // Both knobs are centred at zero. Negative width separates, positive merges.
    static StereoMatrix mixer(float pan, float width, bool swap, bool invert) noexcept;
};
class StereoControl {
  public:
    explicit StereoControl(StereoMatrix matrix = {}) noexcept
        : ll(matrix.ll), lr(matrix.lr), rl(matrix.rl), rr(matrix.rr) {}
    void apply(Block&, int frames, StereoMatrix target, int fade) noexcept;

  private:
    Ramp ll, lr, rl, rr;
};

// 64-tap causal windowed-sinc filter. Each wire retains its own history.
// Immutable coefficient banks are prepared before rendering.
class Converter {
  public:
    static constexpr int taps = 64;
    static constexpr int delay = taps / 2 + 2;
    Converter(int from, int to);
    void reset() noexcept {
        if (bank) history = {};
    }
    void add(const Block& in, int inFrames, Block& out, int outFrames, int channels,
             std::uint64_t clock) noexcept;
    // At the hardware boundary both cursors are derived from the device
    // clock. Do not round the device position via a 48 kHz tick.
    void addAt(const Block& in, int inFrames, Block& out, int outFrames, int channels,
               std::uint64_t sourceStart, std::uint64_t targetStart) noexcept;

  private:
    using Kernel = std::array<float, taps>;
    using Bank = std::vector<Kernel>;
    static Bank makeBank(int from, int to);
    int from, to;
    const Bank* bank = nullptr;
    static constexpr int past = taps + 8; // up to 4:1 device-to-graph ratio
    std::array<std::array<float, past>, 2> history{};
};

struct Auxiliary {
    int index = 1; // Actual plug-in input bus index, 0 is the main bus.
    int channels = 2;
    bool connected = false;
    Block buffer;
};

// Integer-sample delay in the receiving bus's native rate. Only the graph
// builder resizes the storage. A disabled delay owns no samples.
class DelayLine {
  public:
    void prepare(int frames) {
        line.resize(frames);
        index = 0;
    }
    int frames() const noexcept { return int(line.size()); }
    // Discard the previous timeline in constant time, even for a long delay.
    void reset() noexcept { stale = frames(); }
    void apply(Block& block, int count) noexcept {
        if (line.empty()) return;
        for (int i = 0; i < count; ++i) {
            std::swap(block[0][i], line[index][0]);
            std::swap(block[1][i], line[index][1]);
            if (stale) {
                --stale;
                block[0][i] = block[1][i] = 0;
            }
            if (++index == line.size()) index = 0;
        }
    }

  private:
    std::vector<std::array<float, 2>> line;
    std::size_t index = 0;
    int stale = 0;
};

// Scene units are dB, Hz and milliseconds. Only fields listed for the
// particular insert are accepted from the UI.
struct BuiltinParams {
    float gateThreshold = -46, attack = 5, hold = 40, release = 160;
    float highPass = 80, low = 0, mid = 0, midHz = 1000, high = 0;
    float duckThreshold = -22.5f, ratio = 20, depth = 16;
    float input = 0, ceiling = -1, limiterRelease = 60;
    float mode = 0; // 0 = sum, 1 = left, 2 = right.
    bool operator==(const BuiltinParams&) const = default;
};
struct ParamRule {
    const char* name;
    float min, max;
    float BuiltinParams::*field;
};
std::span<const ParamRule> paramRules(std::string_view type) noexcept;
bool validParams(std::string_view type, const BuiltinParams&) noexcept;

struct Effect {
    virtual ~Effect() = default;
    virtual void process(Block& io, int frames, std::span<Auxiliary> aux) noexcept = 0;
    virtual void setParams(const BuiltinParams&) noexcept {}
    // Called only while the render thread is outside the processing graph.
    virtual void recall(const BuiltinParams& p) noexcept { setParams(p); }
    virtual int latency() const noexcept { return 0; }
    virtual float reduction() const noexcept { return 0.f; }
    virtual bool failed() const noexcept { return false; }
};

struct Bus {
    int index = 1;
    int channels = 2;
    auto operator<=>(const Bus&) const = default;
};

struct Slot {
    Id id;
    Id type;
    bool bypass = false;
    std::vector<Bus> buses;
    // An empty reason means the processor is usable.
    std::string error;
    BuiltinParams params;
    bool vst2 = false; // Format of a saved slot, including when its module is unavailable.
};

std::unique_ptr<Effect> builtin(Slot& slot, int rate, int channels);

struct Meter {
    std::atomic<float> peak[2]{}, rms[2]{}, reduction{};
    std::atomic<float> inputPeak[2]{};
    std::atomic<bool> clip{false};
    void measureInput(const Block& block, int count) noexcept;
    void measure(const Block& block, int count, float gr = 0.f) noexcept;
};

} // namespace kotoa
