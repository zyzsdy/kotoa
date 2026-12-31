// SPDX-License-Identifier: AGPL-3.0-only
#include "Graph.h"
#include <chrono>
#include <iostream>
#include "TestHeap.h"

using namespace kotoa;
namespace {
struct Port final : Endpoint {
    unsigned nonfinite = 0;
    double total = 0;
    int count = 0;
    void read(Block& input, int frames, std::uint64_t clock) noexcept override {
        for (int i = 0; i < frames; ++i) {
            const auto x = float(((clock + i) % 103) / 103. - .5);
            input[0][i] = x;
            input[1][i] = x * .75f;
        }
    }
    void write(const Block& output, int frames) noexcept override {
        for (int i = 0; i < frames; ++i) {
            for (int c = 0; c < 2; ++c) {
                if (!std::isfinite(output[c][i])) ++nonfinite;
                total += std::abs(output[c][i]);
            }
        }
        ++count;
    }
};
} // namespace
int main() {
    const auto source = std::make_shared<Port>(), sink = std::make_shared<Port>();
    const auto connect = [&](const Id&, Kind kind) { return kind == Kind::source ? source : sink; };
    Graph graph{
        {{"in", Kind::source, 48000, 2, "input"},
         {"a", Kind::mixer, 48000, 1, "", 0, false, {{"gate", "gate"}, {"eq", "eq"}}},
         {"b", Kind::mixer, 44100, 2, "", 0, false, {{"duck", "duck", false, {{1, 2}}}, {"fold", "mono"}}},
         {"sum", Kind::mixer, 48000, 2, "", 0, false, {{"limit", "limit"}}},
         {"out", Kind::destination, 48000, 2, "output"}},
        {{"a", "in", "a"},
         {"b", "in", "b"},
         {"k", "a", "b", "pre", "duck", 1},
         {"c", "a", "sum"},
         {"d", "b", "sum"},
         {"e", "sum", "out"}}};
    Engine engine;
    Plan* plan = nullptr;
    const auto first = std::make_shared<Plan>(graph, connect);
    graph.wires[2].tap = "after:gate";
    const auto second = std::make_shared<Plan>(graph, connect);
    constexpr unsigned loops = 12000;
    const auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < loops; ++i) {
        if (i < loops / 2 && !(i % 75)) {
            graph.wires[2].tap = (i % 150) ? "after:gate" : "pre";
            plan = engine.publish(std::make_unique<Plan>(graph, connect));
        } else if (i >= loops / 2 && !(i % 3)) {
            plan = engine.publish(i % 6 ? first : second);
            if (i % 5 == 0) plan = engine.publish(i % 6 ? second : first);
        }
        if (i % 21 == 0) {
            auto next = plan->config();
            next.nodes[1].solo = (i % 84) < 42;
            next.nodes[2].solo = (i % 168) < 84;
            next.wires[2].sendLevel = float(i % 100) / 100;
            next.wires[4].sendLevel = (i % 63) ? .5f : 0.f;
            plan->setControls(next);
        }
        plan->params("a").mute = (i % 100) < 9;
        plan->params("b").db = -float(i % 20);
        plan->params("b").pan = float(i % 201) - 100.f;
        plan->params("b").width = float((3 * i) % 201) - 100.f;
        plan->params("b").swap = (i % 32) < 16;
        plan->params("b").invert = (i % 23) < 7;
        plan->params("b").bypass = (i % 162) < 39;
        plan->params("in").channelMode = ChannelMode(i / 13 % 4);
        BuiltinParams settings;
        settings.mode = float(i / 5 % 3);
        settings.ratio = 1 + i % 20;
        settings.midHz = 200 + (i * 130) % 4800;
        settings.high = float(i % 31) - 15;
        settings.low = -settings.high;
        settings.mid = 15;
        settings.ceiling = -float(i % 24);
        for (auto* id : {"gate", "eq", "duck", "fold", "limit"}) plan->plugin(id).effect->setParams(settings);
        plan->plugin("duck").bypass = bool((i / 40) % 2);
        engine.panic = i % 200 == 199;
        if (i >= loops / 2 && i % 11 == 0) {
            Engine::Edit edit(engine);
            edit.replace(i % 2 ? first : second);
            inside = true;
            engine.process(240);
            inside = false;
        } else {
            inside = true;
            engine.process(240);
            inside = false;
        }
        engine.collect();
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << loops << " blocks, " << engine.rendered << " frames, " << allocs << " allocations, " << frees
              << " deallocations, " << sink->nonfinite << " invalid samples, wall time " << elapsed << " s\n";
    return allocs || frees || sink->nonfinite || sink->total < 1 || sink->count != loops ||
           engine.rendered != loops * 240;
}
