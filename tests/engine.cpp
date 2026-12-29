// SPDX-License-Identifier: AGPL-3.0-only
#include "Graph.h"
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <thread>

using namespace kotoa;
namespace {
int assertions = 0;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        ++assertions;                                                                                        \
        if (!(x)) {                                                                                          \
            std::cerr << "failed at line " << __LINE__ << ": " #x "\n";                                      \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)

struct Device : Endpoint {
    int reads = 0, writes = 0;
    float l = .4f, r = .4f;
    Block last;
    void read(Block& input, int n, std::uint64_t) noexcept override {
        ++reads;
        std::fill_n(input[0].data(), n, l);
        std::fill_n(input[1].data(), n, r);
    }
    void write(const Block& output, int) noexcept override {
        last = output;
        ++writes;
    }
};

Node source(Id id, Id key = "") {
    return {id, Kind::source, 48000, 2, key.empty() ? id : key};
}
Node sink(Id id, Id key = "") {
    return {id, Kind::destination, 48000, 2, key.empty() ? id : key};
}

struct Bench {
    std::unordered_map<Id, std::shared_ptr<Device>> devices;
    Engine engine;
    Device& device(const Id& key) { return *devices.at(key); }
    Plan* submit(Graph graph) {
        return engine.publish(std::make_unique<Plan>(std::move(graph), [this](const Id& key, Kind) {
            auto& port = devices[key];
            if (!port) port = std::make_shared<Device>();
            return port;
        }));
    }
    void run(int n = 15) {
        for (int i = 0; i < n; ++i) engine.process(240);
    }
};

void testConverter(int from, int to) {
    // The same signal rendered in very different subdivisions must be identical.
    const auto render = [=](std::span<const int> blocks) {
        Converter src(from, to);
        Block input, output;
        std::uint64_t clock = 0;
        std::vector<float> signal;
        int step = 0;
        while (clock < 48000 * 3) {
            const int len = std::min<int>(blocks[step++ % blocks.size()], int(48000 * 3 - clock));
            const auto start = frameAt(clock, from);
            const auto n = int(frameAt(clock + len, from) - start);
            const auto m = int(frameAt(clock + len, to) - frameAt(clock, to));
            for (int i = 0; i < n; ++i)
                input[0][i] = input[1][i] = float(std::sin(2 * std::numbers::pi * (start + i) * 997. / from));
            output.clear(m);
            src.add(input, n, output, m, 2, clock);
            signal.insert(signal.end(), output[0].begin(), output[0].begin() + m);
            clock += len;
        }
        return signal;
    };
    const auto signal = render(std::array{1, 7, 33, 251, 512, 3, 127});
    CHECK(signal == render(std::array{480}));
    CHECK(signal.size() == 3 * to);
    double err = 0;
    for (size_t i = 100; i < signal.size(); ++i) {
        auto ideal =
            std::sin(2 * std::numbers::pi * 997 * (double(i) / to - double(Converter::delay) / from));
        err = std::max(err, std::abs(signal[i] - ideal));
    }
    std::cout << from << " -> " << to << " Hz: " << signal.size() << " frames, max error " << err << "\n";
    CHECK(err < .0001);
}

Graph scenario() {
    Node music{"music", Kind::mixer, 44100};
    music.slots = {{"compress", "duck", false, {{1, 2}}}};
    return {{source("v"),
             source("m"),
             {"voice", Kind::mixer, 48000, 1},
             music,
             {"master"},
             sink("call"),
             sink("phones"),
             sink("obs"),
             sink("compressed")},
            {{"a", "v", "voice"},
             {"b", "m", "music"},
             {"c", "voice", "music", "pre", "compress", 1},
             {"d", "voice", "call"},
             {"e", "music", "phones", "raw"},
             {"f", "voice", "master"},
             {"g", "music", "master"},
             {"h", "master", "obs"},
             {"i", "music", "compressed"}}};
}

void testScene() {
    Bench b;
    auto graph = scenario();
    auto* p = b.submit(graph);
    b.device("v").l = .6f;
    b.device("v").r = .4f;
    b.device("m").l = .22f;
    b.device("m").r = .1f;
    b.run(100);
    auto get = [&](const char* key, int c = 0) { return b.device(key).last[c][239]; };
    CHECK(std::abs(get("call") - .5f) < .001f);
    CHECK(std::abs(get("phones", 1) - .1f) < .001f);
    CHECK(std::abs(get("phones") - .22f) < .001f);
    CHECK(get("compressed") < .04f && get("compressed") > .02f);
    CHECK(std::abs(get("obs") - .5f - get("compressed")) < .0001f);
    CHECK(p->latency("phones") > 1.4 && p->latency("phones") < 1.6);
    CHECK(b.device("v").reads == 100 && b.device("call").writes == 100);
    p->params("voice").mute = true;
    b.run(3);
    CHECK(get("call") == 0 && get("compressed") < .04f); // pre-fader still drives the compressor
    p->plugin("compress").bypass = true;
    b.run(3);
    CHECK(std::abs(get("compressed") - .22f) < .001f);
    b.device("m").l = b.device("m").r = 0;
    p->plugin("compress").bypass = false;
    b.run();
    CHECK(get("compressed") == 0 && get("phones") == 0);
    graph.wires[2].tap = "post";
    graph.nodes[2].mute = true;
    b.device("m").l = b.device("m").r = .22f;
    b.submit(graph);
    b.run(20);
    CHECK(std::abs(get("compressed") - .22f) < .001f);
    const auto calls = b.device("call").writes;
    graph.nodes[2].mute = false;
    graph.nodes[3].slots.insert(graph.nodes[3].slots.begin(), {"lost", "unavailable"});
    auto* q = b.submit(graph);
    b.run(20);
    CHECK(b.device("call").writes == calls + 20);
    CHECK(!q->plugin("lost").effect && q->plugin("compress").aux[0].connected);
    CHECK(get("compressed") < .04f);
    b.engine.panic = true;
    b.run(1);
    CHECK(get("call") == 0 && get("phones") == 0 && get("obs") == 0);
    b.engine.panic = false;
    b.device("phones").ready = false;
    b.run();
    CHECK(get("phones") == 0 && get("call") > .49f);
    b.run(1000);
    CHECK(get("obs") > .49f);
    CHECK(get("call") == .5f);
}

void testValidation() {
    Bench bench;
    auto good = scenario();
    bench.submit(good);
    auto rejects = [&](auto change) {
        auto bad = good;
        change(bad);
        try {
            bench.submit(bad);
        } catch (const GraphError& e) {
            return e.path;
        }
        return std::vector<Id>{};
    };
    CHECK(rejects([](auto& g) { g.wires.push_back({"x", "music", "voice"}); }).size() == 3);
    CHECK(rejects([](auto& g) { g.wires.push_back({"x", "music", "music"}); }).size() == 2);
    CHECK(rejects([](auto& g) { g.wires[2].bus = 55; }).size());
    CHECK(rejects([](auto& g) { g.wires[3].tap = "after:missing"; }).size());
    CHECK(rejects([](auto& g) { g.nodes[1].rate = 0; }).size());
    CHECK(rejects([](auto& g) { g.nodes[1].db = NAN; }).size());
    CHECK(rejects([](auto& g) { g.wires[0].from = "call"; }).size());
    CHECK(rejects([](auto& g) { g.wires.push_back(g.wires.back()); }).size());
    bench.run();
    CHECK(bench.device("call").last[0][239] == .4f);
}

void testSharedAndFade() {
    Bench b;
    Graph g{{source("a", "in"), source("b", "in"), {"mix"}, sink("d", "out"), sink("e", "out")},
            {{"a", "a", "mix"}, {"b", "b", "mix"}, {"c", "mix", "d"}, {"d", "mix", "e"}}};
    auto* p = b.submit(g);
    b.run();
    CHECK(b.device("in").reads == 15 && b.device("out").writes == 15);
    CHECK(b.device("out").last[0][239] == 1.6f);
    CHECK(p->params("d").meter.clip);
    p->params("mix").mute = true;
    b.run(1);
    CHECK(std::abs(b.device("out").last[0][239] - .8f) < .001);
    b.run(1);
    CHECK(b.device("out").last[0][239] == 0);
    b.submit(g);
    b.run(1);
    CHECK(std::abs(b.device("out").last[0][239] - .8f) < .001);
    b.run(1);
    CHECK(b.device("out").last[0][239] == 1.6f);
}

void testSceneRecall() {
    struct Count final : Effect {
        int calls = 0;
        void process(Block&, int, std::span<Auxiliary>) noexcept override { ++calls; }
    };
    auto in = std::make_shared<Device>(), out = std::make_shared<Device>();
    const auto connect = [&](const Id&, Kind kind) { return kind == Kind::source ? in : out; };
    Graph g{{source("in"), {"mix", Kind::mixer, 48000, 2, "", 0, false, {{"fx", "eq"}}}, sink("out")},
            {{"a", "in", "mix"}, {"b", "mix", "out"}}};
    auto a = std::make_shared<Plan>(g, connect, [](Slot&, int, int) { return std::make_unique<Count>(); });
    auto& count = static_cast<Count&>(*a->plugin("fx").effect);
    g.nodes[1].mute = true;
    auto b = std::make_shared<Plan>(g, connect);
    Engine engine;
    engine.publish(a);
    engine.process(480);
    engine.publish(b);
    engine.publish(a);
    engine.process(480);
    CHECK(count.calls == 2 && in->reads == 2 && out->writes == 2);
    CHECK(out->last[0][479] == in->l);

    // A's fading output cannot write to a new connection opened for B.
    ++out->connection;
    b->attachPorts();
    engine.publish(b);
    engine.process(240);
    CHECK(out->writes == 3 && out->last[0][0] == 0 && out->last[0][239] == 0);
    engine.process(240);
    a->attachPorts();
    engine.publish(a);
    engine.process(480);
    CHECK(out->last[0][479] == in->l);

    // Re-entering a dormant graph discards samples queued by its previous run.
    DelayLine delay;
    delay.prepare(300);
    Block samples;
    samples[0].fill(1.f);
    delay.apply(samples, 480);
    delay.reset();
    samples.clear(480);
    delay.apply(samples, 240);
    delay.apply(samples, 240);
    CHECK(std::all_of(samples[0].begin(), samples[0].begin() + 240, [](float x) { return x == 0; }));
}

void testSharedProcessor() {
    struct Count final : Effect {
        int calls = 0;
        void process(Block&, int, std::span<Auxiliary>) noexcept override { ++calls; }
    };
    auto in = std::make_shared<Device>(), out = std::make_shared<Device>();
    const auto connect = [&](const Id&, Kind kind) { return kind == Kind::source ? in : out; };
    auto processor = std::make_shared<Count>();
    const auto bind = [&](Slot&, int, int) { return processor; };
    Graph g{{source("in"), {"mix", Kind::mixer, 48000, 2, "", 0, false, {{"fx", "eq"}}}, sink("out")},
            {{"a", "in", "mix"}, {"b", "mix", "out"}}};
    auto a = std::make_shared<Plan>(g, connect, bind);
    g.nodes[1].mute = true;
    auto b = std::make_shared<Plan>(g, connect, bind);
    Engine engine;
    engine.publish(a);
    engine.process(480);
    CHECK(processor->calls == 1 && out->last[0][479] == in->l);
    {
        Engine::Edit edit(engine);
        // A slow state transfer must never block, double-process, or leak
        // unprocessed mic input. Continue draining the endpoints instead.
        engine.process(240);
        CHECK(processor->calls == 1 && in->reads == 2 && out->writes == 2);
        CHECK(out->last[0][0] > 0.f && out->last[0][0] < in->l && out->last[0][47] == 0.f);
        engine.process(240);
        CHECK(out->last[0][0] == 0.f && out->last[0][239] == 0.f);
        edit.replace(b);
    }
    engine.process(240);
    CHECK(processor->calls == 2 && out->last[0][239] == 0.f);
    for (int i = 0; i < 50; ++i) {
        Engine::Edit edit(engine);
        edit.replace(i % 2 ? a : b);
    }
    engine.process(240);
    CHECK(processor->calls == 3 && out->last[0][239] == in->l);
    {
        Engine::Edit edit(engine);
        a->setControls(g, true);
        edit.replace(a);
    }
    engine.process(240);
    CHECK(processor->calls == 4 && out->last[0][0] > 0 && out->last[0][47] == 0.f);
    engine.panic = true;
    {
        Engine::Edit edit(engine);
        engine.process(240);
        CHECK(out->last[0][0] == 0.f);
    }
    CHECK(in->reads == 7 && out->writes == 7 && engine.rendered == 1920);
}

void testHandoff() {
    Bench bench;
    const auto g = scenario();
    bench.submit(g);
    std::atomic<bool> go{true};
    std::thread render([&] {
        while (go) bench.engine.process(128);
    });
    for (int i = 0; i < 1500; ++i) {
        auto* plan = bench.submit(g);
        plan->params("master").db = -float(i % 40);
        plan->plugin("compress").bypass = i % 2 == 0;
    }
    go = false;
    render.join();
    bench.engine.collect();
    CHECK(bench.engine.rendered > 0);
}
} // namespace

int main() {
    testConverter(44100, 48000);
    testConverter(48000, 44100);
    testScene();
    testValidation();
    testSharedAndFade();
    testSceneRecall();
    testSharedProcessor();
    testHandoff();
    std::cout << assertions << " assertions passed\n";
}
