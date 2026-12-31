// SPDX-License-Identifier: AGPL-3.0-only
#include "Graph.h"
#include "TestHeap.h"
#include <iostream>
#include <numbers>

using namespace kotoa;
namespace {
constexpr double pi = std::numbers::pi;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << __LINE__ << ": " #x "\n";                                                           \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)
bool near(float value, float expected, float tolerance = .03f) {
    if (std::abs(value - expected) <= tolerance) return true;
    std::cerr << "got " << value << ", expected " << expected << "\n";
    return false;
}

void reference(int rate) {
    Loudness meter;
    Block block;
    auto signal = [&](int frames, double frequency, float level, bool stereo) {
        for (int start = 0; start < frames;) {
            const int count = std::min(frames - start, 317);
            for (int i = 0; i < count; ++i) {
                const auto x = level * float(std::sin(2 * pi * frequency * (start + i) / rate + pi / 4));
                block[0][i] = x;
                block[1][i] = stereo ? x : 0;
            }
            inside = true;
            meter.process(block, count);
            inside = false;
            start += count;
        }
    };
    meter.reset(rate, 1, true);
    signal(rate * 3 - 1, 997, .1f, false);
    CHECK(meter.read().intervals == 29 && !meter.read().size);
    CHECK(near(meter.read().momentary, -23.01f));
    signal(1, 997, .1f, false);
    CHECK(meter.read().size == 1 && near(meter.read().shortTerm, -23.01f));
    CHECK(near(meter.read().truePeak, -20.f));
    signal(rate * 3, 997, .1f, true);
    CHECK(near(meter.read().shortTerm, -20.f));
    signal(rate * 4, 0, 0, true);
    CHECK(meter.read().momentary == -120 && meter.read().shortTerm == -120);
    CHECK(meter.read().truePeak == -120 && meter.read().maximum >= -20.01f);

    // Cross-checked with FFmpeg ebur128 on stereo -20 dBFS sine waves.
    // A flat RMS meter can match the 997 Hz case but not these two.
    signal(rate * 4, 50, .1f, true);
    CHECK(near(meter.read().shortTerm, -24.6f, .06f));
    signal(rate * 4, 10000, .1f, true);
    CHECK(near(meter.read().shortTerm, -16.6f, .06f));

    // The four samples per cycle all have magnitude 0.778. A sample-peak
    // implementation would miss the reconstructed peak over full scale.
    meter.reset(rate, 2, true);
    signal(rate * 2, rate / 4., 1.1f, true);
    CHECK(near(meter.read().truePeak, decibels(1.1f)));
    CHECK(meter.read().maximum > 0 && meter.read().size == 0);
    meter.reset(rate, 3, true);
    signal(rate * 64, 997, .01f, true);
    const auto& result = meter.read();
    CHECK(result.intervals == 640 && result.size == 300 && result.head == 6);
    CHECK(near(result.history[result.head], -40.f) && near(result.maximum, -40.f, .1f));
}

struct Tone : Endpoint {
    void read(Block& block, int frames, std::uint64_t tick) noexcept override {
        for (int i = 0; i < frames; ++i)
            block[0][i] = block[1][i] = .1f * float(std::sin(2 * pi * 997 * (tick + i) / clockRate));
    }
};

void routing() {
    const auto input = std::make_shared<Tone>(), output = std::make_shared<Tone>();
    Graph graph{{{"in", Kind::source, 48000, 2, "input"},
                 {"mix", Kind::mixer, 44100, 2, "", -6},
                 {"a", Kind::destination, 48000, 2, "out"},
                 {"b", Kind::destination, 48000, 2, "out"}},
                {{"input", "in", "mix"}, {"one", "mix", "a"}, {"two", "mix", "b"}},
                "mix"};
    Engine engine;
    auto* plan = engine.publish(std::make_shared<Plan>(
        graph, [&](const Id&, Kind kind) { return kind == Kind::source ? input : output; }));
    auto run = [&](int frames) {
        inside = true;
        while (frames > 0) {
            const int count = std::min(frames, 191);
            engine.process(count);
            frames -= count;
        }
        inside = false;
    };
    run(4 * clockRate);
    CHECK(near(plan->loudness()->shortTerm, -26.f));
    graph.nodes[1].db = -12;
    plan->setControls(graph);
    run(4 * clockRate);
    CHECK(plan->loudness()->intervals == 80 && near(plan->loudness()->shortTerm, -32.f));
    plan->setControls(graph, true); // Another scene can reuse the same topology and IDs.
    CHECK(!plan->loudness());
    run(clockRate);
    CHECK(plan->loudness()->intervals == 10 && plan->loudness()->size == 0);
    graph.nodes[1].mute = true;
    plan->setControls(graph);
    run(4 * clockRate);
    CHECK(plan->loudness()->shortTerm == -120);
    graph.nodes[1].mute = false;
    graph.loudnessSource = "a";
    plan->setControls(graph);
    CHECK(!plan->loudness());
    run(4 * clockRate);
    CHECK(plan->loudness()->intervals == 40 && near(plan->loudness()->shortTerm, -25.98f));
    engine.panic = true;
    run(4 * clockRate);
    CHECK(plan->loudness()->shortTerm == -120 && plan->loudness()->maximum > -27);
    plan->resetLoudness();
    run(clockRate);
    CHECK(!plan->loudness()->size && plan->loudness()->maximum == -120);
    output->ready = false;
    run(100);
    CHECK(!plan->loudness()->available);
    output->ready = true;
    run(100);
    CHECK(plan->loudness()->available && !plan->loudness()->intervals);
    graph.loudnessSource = "in";
    try {
        plan->setControls(graph);
        CHECK(false);
    } catch (const GraphError&) {
    }
    CHECK(plan->loudness());
    graph.loudnessSource.clear();
    plan->setControls(graph);
    run(clockRate);
    CHECK(!plan->loudness());
}
} // namespace

int main() {
    reference(44100);
    reference(48000);
    routing();
    CHECK(!allocs && !frees);
    std::cout << "Loudness windows, true peak, routing and realtime checks passed\n";
}
