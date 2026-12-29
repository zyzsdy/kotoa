// SPDX-License-Identifier: AGPL-3.0-only
#include "Dsp.h"
#include <numbers>

namespace kotoa {
std::span<const ParamRule> paramRules(std::string_view type) noexcept {
    using P = BuiltinParams;
    static constexpr ParamRule gate[]{{"threshold", -80, 0, &P::gateThreshold},
                                      {"attack", .1f, 100, &P::attack},
                                      {"hold", 0, 500, &P::hold},
                                      {"release", 5, 2000, &P::release}};
    static constexpr ParamRule eq[]{{"highPass", 0, 500, &P::highPass},
                                    {"low", -15, 15, &P::low},
                                    {"mid", -15, 15, &P::mid},
                                    {"midHz", 200, 5000, &P::midHz},
                                    {"high", -15, 15, &P::high}};
    static constexpr ParamRule duck[]{{"threshold", -60, 0, &P::duckThreshold},
                                      {"ratio", 1, 20, &P::ratio},
                                      {"attack", .1f, 100, &P::attack},
                                      {"release", 5, 2000, &P::release},
                                      {"depth", 0, 60, &P::depth}};
    static constexpr ParamRule limit[]{{"input", -12, 24, &P::input},
                                       {"ceiling", -24, 0, &P::ceiling},
                                       {"release", 5, 2000, &P::limiterRelease}};
    static constexpr ParamRule mono[]{{"mode", 0, 2, &P::mode}};
    if (type == "gate") return gate;
    if (type == "eq") return eq;
    if (type == "duck") return duck;
    if (type == "limit") return limit;
    if (type == "mono") return mono;
    return {};
}

bool validParams(std::string_view type, const BuiltinParams& params) noexcept {
    for (const auto& rule : paramRules(type)) {
        const float x = params.*rule.field;
        if (!(x >= rule.min && x <= rule.max)) return false;
    }
    return type != "mono" || std::trunc(params.mode) == params.mode;
}

namespace {
// Publish a complete edit (including preset resets) at a block boundary. One
// control writer and one render reader each exclusively own a snapshot. The
// third slot is exchanged, so even rapid edits never make the callback wait.
class ParamExchange {
  public:
    void publish(const BuiltinParams& params) noexcept {
        slots[writer] = params;
        writer = pending.exchange(writer | dirty, std::memory_order_acq_rel) & ~dirty;
    }
    const BuiltinParams& read() noexcept {
        if (pending.load(std::memory_order_acquire) & dirty)
            reader = pending.exchange(reader, std::memory_order_acq_rel) & ~dirty;
        return slots[reader];
    }

  private:
    static constexpr unsigned dirty = 4;
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    BuiltinParams slots[3];
    unsigned writer = 1, reader = 2;
    std::atomic<unsigned> pending{0};
};

// Each shelf uses a one-pole low/high split. The tunable mid band is the
// band-pass output of a state-variable filter with Q = 1. Unity gains are flat.
struct EqChannel {
    float cut = 0, bass = 0, treble = 0, ic1 = 0, ic2 = 0;
    static float lowPass(float x, float& z, float coefficient) noexcept {
        const float v = (x - z) * coefficient;
        const float y = z + v;
        z = y + v;
        return y;
    }
    float process(float x, float hp, float mix, float lo, float hi, float g, float low, float mid,
                  float high) noexcept {
        cut += hp * (x - cut);
        x -= mix * cut;
        x += low * lowPass(x, bass, lo);
        const float band = (ic1 + g * (x - ic2)) / (1.f + g * (1.f + g));
        const float bottom = ic2 + g * band;
        ic1 = 2.f * band - ic1;
        ic2 = 2.f * bottom - ic2;
        x += mid * band;
        x += high * (x - lowPass(x, treble, hi));
        return x;
    }
};

struct Equalizer {
    EqChannel channels[2];
    Ramp hp, mix, low, mid, midG, high;
    float lo, hi;
    void configure(const BuiltinParams& p, int rate, int fade) noexcept {
        const float scale = std::numbers::pi_v<float> / rate;
        const auto shelf = [scale](float hz) {
            const float g = std::tan(hz * scale);
            return g / (1.f + g);
        };
        lo = shelf(120);
        hi = shelf(6000);
        auto update = [fade](Ramp& ramp, float value) {
            if (fade)
                ramp.set(value, fade);
            else
                ramp = Ramp(value);
        };
        update(hp, 1.f - std::exp(-2.f * scale * std::max(1.f, p.highPass)));
        update(mix, p.highPass > 0 ? 1.f : 0.f);
        update(low, gain(p.low) - 1.f);
        update(mid, gain(p.mid) - 1.f);
        update(midG, std::tan(p.midHz * scale));
        update(high, gain(p.high) - 1.f);
    }
    void process(Block& io, int n) noexcept {
        for (int i = 0; i < n; ++i) {
            const float cut = hp.next(), wet = mix.next(), g = midG.next();
            const float l = low.next(), m = mid.next(), h = high.next();
            for (int c = 0; c < 2; ++c)
                io[c][i] = channels[c].process(io[c][i], cut, wet, lo, hi, g, l, m, h);
        }
    }
};

class Stock final : public Effect {
  public:
    enum Mode { gate, eq, duck, limit, mono };
    Stock(Mode kind, int hz, const BuiltinParams& initial)
        : mode(kind), rate(hz), amount(kind == gate ? 0.f : 1.f) {
        configure(initial, 0);
        setParams(initial);
    }

    void setParams(const BuiltinParams& p) noexcept override { edits.publish(p); }
    void recall(const BuiltinParams& p) noexcept override {
        // Do not carry a previous channel's gate, ducking or filter history
        // into another scene using the same processor.
        held = 0;
        envelope = 0;
        amount = mode == gate ? 0.f : 1.f;
        for (auto& channel : equalizer.channels) channel = {};
        configure(p, 0);
        setParams(p);
    }

    void process(Block& io, int n, std::span<Auxiliary> aux) noexcept override {
        const auto& next = edits.read();
        if (params != next) configure(next, rate / 100);
        if (mode == eq) return equalizer.process(io, n);
        if (mode == mono) return fold.apply(io, n, mapping, rate / 100);

        const Block& key = mode == duck && !aux.empty() && aux[0].connected ? aux[0].buffer : io;
        for (int i = 0; i < n; ++i) {
            float& l = io[0][i];
            float& r = io[1][i];
            if (mode == limit) {
                const float input = drive.next();
                l *= input;
                r *= input;
                // Instantaneous linked attack enforces the ceiling even on
                // the very first transient. Recover smoothly without lookahead.
                const float peak = std::max(std::abs(l), std::abs(r));
                amount = std::min(ceiling / std::max(ceiling, peak), amount + release * (1.f - amount));
            } else {
                const float peak = std::max(std::abs(key[0][i]), std::abs(key[1][i]));
                if (mode == gate) {
                    if (peak >= threshold) held = hold;
                    const bool open = peak >= threshold || held > 0;
                    if (held > 0) --held;
                    amount += open ? attack * (1.f - amount) : -release * amount;
                } else {
                    envelope += (peak - envelope) * (peak > envelope ? attack : release);
                    const float target =
                        envelope <= threshold ? 1.f : std::max(floor, std::pow(threshold / envelope, slope));
                    amount += attack * (target - amount);
                }
            }
            l *= amount;
            r *= amount;
        }
    }

    float reduction() const noexcept override { return mode == duck ? decibels(amount) : 0.f; }

  private:
    void configure(const BuiltinParams& p, int fade) noexcept {
        params = p;
        const auto speed = [this](float ms) { return 1.f - std::exp(-1000.f / (ms * rate)); };
        switch (mode) {
        case eq:
            equalizer.configure(p, rate, fade);
            break;
        case mono:
            mapping = StereoMatrix::channels(p.mode == 0   ? ChannelMode::sum
                                             : p.mode == 1 ? ChannelMode::left
                                                           : ChannelMode::right);
            if (!fade) fold = StereoControl(mapping);
            break;
        case limit:
            if (!fade)
                drive = Ramp(gain(p.input));
            else
                drive.set(gain(p.input), fade);
            ceiling = gain(p.ceiling);
            release = speed(p.limiterRelease);
            break;
        case gate:
        case duck:
            threshold = std::pow(10.f, (mode == duck ? p.duckThreshold : p.gateThreshold) / 20.f);
            attack = speed(p.attack);
            release = speed(p.release);
            hold = int(std::lround(p.hold * rate / 1000.f));
            held = std::min(held, hold);
            slope = 1.f - 1.f / p.ratio;
            floor = std::pow(10.f, -p.depth / 20.f);
            break;
        }
    }
    Mode mode;
    int rate;
    ParamExchange edits;
    BuiltinParams params;
    float amount, threshold{}, attack{}, release{}, slope{}, floor{}, envelope{}, ceiling{};
    int hold{}, held{};
    Ramp drive;
    Equalizer equalizer;
    StereoMatrix mapping;
    StereoControl fold;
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
        mode = Stock::limit;
    else if (slot.type == "mono") {
        if (channels != 2) {
            slot.error = "仅支持立体声";
            return {};
        }
        mode = Stock::mono;
    } else {
        slot.error = "缺失插件";
        return {};
    }
    if (!validParams(slot.type, slot.params)) {
        slot.error = "内置插件参数无效";
        return {};
    }
    return std::make_unique<Stock>(mode, rate, slot.params);
}
} // namespace kotoa
