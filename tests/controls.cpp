// SPDX-License-Identifier: AGPL-3.0-only
#include "Graph.h"
#include <iostream>
#include <map>
#include <thread>

using namespace kotoa;
namespace {
int checks = 0;
void expect(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
void near(float x, float y, float tolerance = .0001f) {
    if (!(std::abs(x - y) < tolerance)) std::cerr << "got " << x << ", expected " << y << "\n";
    expect(std::abs(x - y) < tolerance, "unexpected sample");
}

struct MemoryPort final : Endpoint {
    float l = .8f, r = .2f;
    Block last;
    int count = 0;
    void read(Block& io, int n, std::uint64_t) noexcept override {
        std::fill_n(io[0].data(), n, l);
        std::fill_n(io[1].data(), n, r);
    }
    void write(const Block& io, int n) noexcept override {
        last = io;
        count = n;
    }
    void verify(float left, float right) const {
        expect(count > 0, "missing endpoint block");
        near(last[0][count - 1], left);
        near(last[1][count - 1], right);
    }
};
Node destination(const Id& id) {
    return {id, Kind::destination, clockRate, 2, id};
}
struct Bench {
    Graph graph{{{"source", Kind::source, clockRate, 2, "input"},
                 {"strip"},
                 destination("out"),
                 destination("raw"),
                 destination("pre")},
                {{"in", "source", "strip"},
                 {"main", "strip", "out"},
                 {"dry", "strip", "raw", "raw"},
                 {"early", "strip", "pre", "pre"}}};
    std::map<Id, std::shared_ptr<MemoryPort>> ports;
    Engine engine;
    Plan* plan{};
    MemoryPort& port(const Id& id) { return *ports.at(id); }
    Node& strip() { return graph.nodes[1]; }
    void start(const Instantiate& create = builtin) {
        plan = engine.publish(std::make_unique<Plan>(
            graph, [this](const Id& key, Kind) { return ports[key] = std::make_shared<MemoryPort>(); },
            create));
    }
    void run(int blocks = 8) {
        expect(plan->structurallyEqual(graph), "control change requested a rebuild");
        plan->setControls(graph);
        for (int i = 0; i < blocks; ++i) engine.process(240);
    }
};

void stereo(int rate) {
    Bench b;
    auto& n = b.strip();
    n.rate = rate;
    b.start();
    b.run();
    b.port("out").verify(.8f, .2f);
    n.pan = -100;
    b.run();
    b.port("out").verify(.8f, 0);
    b.port("pre").verify(.8f, 0);
    b.port("raw").verify(.8f, .2f);
    n.pan = 100;
    b.run();
    b.port("out").verify(0, .2f);
    n.pan = 0;
    n.width = -20;
    b.run();
    b.port("out").verify(.86f, .14f);
    n.width = -100;
    b.run();
    b.port("out").verify(1.1f, -.1f);
    n.width = 100;
    b.run();
    b.port("out").verify(.5f, .5f);
    n.width = 0;
    n.swap = true;
    b.run();
    b.port("out").verify(.2f, .8f);
    n.invert = true;
    n.pan = 50;
    n.db = -6;
    b.run();
    b.port("pre").verify(-.1f, -.8f);
    b.port("out").verify(-.1f * gain(-6), -.8f * gain(-6));
    n.bypass = true;
    b.run();
    b.port("pre").verify(.8f, .2f);
    b.port("out").verify(.8f, .2f);
    n.mute = true;
    b.run();
    b.port("out").verify(0, 0);
    b.port("pre").verify(.8f, .2f);
    n.bypass = false;
    n.mute = false;
    b.run();
    b.port("out").verify(-.1f * gain(-6), -.8f * gain(-6));
    b.engine.panic = true;
    n.bypass = true;
    b.run();
    for (const auto* id : {"raw", "pre", "out"}) b.port(id).verify(0, 0);
}

void sendLevels(int rate) {
    Bench b;
    b.strip().rate = rate;
    b.strip().slots.push_back({"fold", "mono"});
    b.graph.nodes.push_back(destination("insert"));
    auto& wires = b.graph.wires;
    wires.push_back({"mid", "strip", "insert", "after:fold"});
    wires.push_back({"parallel", "source", "out"});
    wires[0].sendLevel = .5f;
    wires[1].sendLevel = .25f;
    wires[2].sendLevel = .75f;
    wires[3].sendLevel = 0;
    wires[4].sendLevel = .6f;
    wires[5].sendLevel = .5f;
    b.start();
    b.run();
    b.port("raw").verify(.3f, .075f);
    b.port("insert").verify(.15f, .15f);
    b.port("pre").verify(0, 0);
    b.port("out").verify(.4625f, .1625f);
    // Zero the parallel path without attenuating the other summand, and
    // restore the pre-fader send even though the post-fader output is muted.
    wires[5].sendLevel = 0;
    b.run(1);
    b.port("out").verify(.2625f, .1125f);
    b.run(1);
    b.port("out").verify(.0625f, .0625f);
    wires[3].sendLevel = .8f;
    b.strip().mute = true;
    b.run();
    b.port("out").verify(0, 0);
    b.port("pre").verify(.2f, .2f);
    b.strip().bypass = true;
    b.run();
    b.port("insert").verify(.24f, .06f);
    b.port("pre").verify(.32f, .08f);
    b.port("out").verify(0, 0);
    wires[5].sendLevel = 1;
    b.run();
    b.port("out").verify(.8f, .2f);
    for (float invalid : {-1.f, 1.01f, NAN, INFINITY}) {
        auto edit = b.graph;
        edit.nodes[0].mute = true;
        edit.wires[0].sendLevel = 0;
        edit.wires.back().sendLevel = invalid;
        try {
            b.plan->setControls(edit);
            throw std::runtime_error("invalid send accepted");
        } catch (const GraphError&) {
            b.engine.process(512);
            b.port("out").verify(.8f, .2f);
            b.port("raw").verify(.3f, .075f);
        }
    }
}

void reopenSends(int rate) {
    Bench b;
    b.strip().rate = rate;
    b.graph.wires[1].sendLevel = 0;
    b.graph.wires.push_back({"parallel", "source", "out"});
    b.graph.wires.back().sendLevel = 0;
    b.start();
    b.run();
    b.port("out").verify(0, 0);
    expect((b.plan->wireDelay("parallel") > 0) == (rate != clockRate), "unexpected dry-path delay");
    // Reopening a silent path must fade in immediately, even when the
    // converter or the compensating delay has never been audible.
    for (auto* wire : {&b.graph.wires[1], &b.graph.wires.back()}) {
        for (bool opening : {true, false}) {
            wire->sendLevel = opening ? 1.f : 0.f;
            b.plan->setControls(b.graph);
            int elapsed = 0;
            for (int frames : {73, 176, 244}) {
                b.engine.process(frames);
                const auto& out = b.port("out");
                expect(out.count == frames, "incomplete send block");
                for (int i = 0; i < frames; ++i) {
                    const float progress = std::min(1.f, float(++elapsed) / fadeFrames);
                    const float level = opening ? progress : 1.f - progress;
                    near(out.last[0][i], .8f * level);
                    near(out.last[1][i], .2f * level);
                }
            }
        }
    }
}

void soloRouting() {
    Bench b;
    b.graph = {{{"voice"},
                {"music"},
                {"bus"},
                {"monitor"},
                {"preamp"},
                {"mic", Kind::source, clockRate, 2, "mic"},
                {"player", Kind::source, clockRate, 2, "player"},
                destination("live"),
                destination("phones"),
                destination("call"),
                {"direct", Kind::destination, clockRate, 2, "live"}},
               {{"input", "mic", "preamp"},
                {"v", "preamp", "voice"},
                {"m", "player", "music"},
                {"v-bus", "voice", "bus"},
                {"m-bus", "music", "bus"},
                {"v-call", "voice", "call"},
                {"m-monitor", "music", "monitor", "raw"},
                {"monitor-phones", "monitor", "phones"},
                {"bus-live", "bus", "live"},
                {"parallel", "mic", "direct"},
                {"dry", "preamp", "phones", "pre"}}};
    auto& voice = b.graph.nodes[0];
    auto& music = b.graph.nodes[1];
    auto& bus = b.graph.nodes[2];
    b.start();
    b.port("mic").l = .2f;
    b.port("mic").r = 0;
    b.port("player").l = 0;
    b.port("player").r = .4f;
    b.run();
    b.port("live").verify(.4f, .4f);
    b.port("phones").verify(.2f, .4f);
    voice.solo = true;
    b.run();
    b.port("live").verify(.2f, 0);
    b.port("call").verify(.2f, 0);
    b.port("phones").verify(0, 0);
    expect(!b.plan->params("music").mute && !b.plan->params("bus").mute, "solo changed mute");
    music.solo = true;
    b.run();
    b.port("live").verify(.2f, .4f);
    b.port("phones").verify(0, .4f);
    music.mute = true;
    b.run();
    b.port("live").verify(.2f, 0);
    b.port("phones").verify(0, .4f);
    voice.solo = music.solo = music.mute = false;
    bus.solo = true;
    b.run();
    b.port("live").verify(.2f, .4f);
    b.port("phones").verify(0, 0);
    b.port("call").verify(0, 0);
    // A scene recall must apply every exclusion before its first sample.
    bus.solo = false;
    music.solo = true;
    b.graph.wires[4].sendLevel = .25f;
    b.plan->setControls(b.graph, true);
    b.engine.process(1);
    b.port("live").verify(0, .1f);
    b.port("phones").verify(0, .4f);
    b.port("call").verify(0, 0);
    music.solo = false;
    b.run();
    b.port("live").verify(.4f, .1f);
    b.port("phones").verify(.2f, .4f);
    b.port("call").verify(.2f, 0);
}

void soloSidechain() {
    struct KeyMeter final : Effect {
        float key = 0;
        void process(Block&, int frames, std::span<Auxiliary> aux) noexcept override {
            key = aux.front().buffer[0][frames - 1];
        }
    };
    Bench b;
    b.graph.nodes.push_back({"key", Kind::mixer, 44100});
    b.strip().slots.push_back({"fx", "probe", false, {{1, 1}}});
    b.graph.wires.push_back({"key-source", "source", "key"});
    b.graph.wires.push_back({"key-send", "key", "strip", "pre", "fx", 1, .4f});
    b.graph.wires.push_back({"key-out", "key", "out"});
    auto meter = std::make_shared<KeyMeter>();
    b.strip().solo = true;
    b.start([&](Slot&, int, int) { return meter; });
    b.run();
    near(meter->key, .2f);
    b.port("out").verify(.8f, .2f);
    b.graph.wires[5].sendLevel = 0;
    b.run();
    near(meter->key, 0);
    b.graph.wires[5].sendLevel = 1;
    b.strip().solo = false;
    b.graph.nodes.back().solo = true;
    b.run();
    near(meter->key, .5f);
    b.port("out").verify(.8f, .2f);
    b.port("raw").verify(0, 0);
    b.port("pre").verify(0, 0);
}

void monoMixer() {
    Bench b;
    auto& n = b.strip();
    n.channels = 1;
    n.pan = 100;
    n.slots.push_back({"mono", "mono"});
    b.start();
    expect(!b.plan->plugin("mono").effect, "mono insert must require stereo I/O");
    b.run();
    b.port("raw").verify(.5f, .5f);
    b.port("pre").verify(0, .5f);
    n.bypass = true;
    b.run();
    b.port("raw").verify(.8f, .2f);
    b.port("out").verify(.8f, .2f);
}

void channelMapping() {
    Bench b;
    b.graph.nodes.push_back({"reference", Kind::source, clockRate, 2, "input"});
    b.graph.nodes.push_back(destination("second"));
    b.graph.wires.push_back({"separate", "reference", "second"});
    b.start();
    auto& input = b.port("input");
    auto& source = b.graph.nodes[0];
    auto& output = b.graph.nodes[2];
    input.l = .55f;
    input.r = 0;
    source.channelMode = ChannelMode::left;
    b.run();
    b.port("out").verify(.55f, .55f);
    b.port("second").verify(.55f, 0);
    input.l = 0;
    input.r = -.67f;
    source.channelMode = ChannelMode::right;
    b.run();
    b.port("out").verify(-.67f, -.67f);
    source.channelMode = ChannelMode::sum;
    b.run();
    b.port("out").verify(-.335f, -.335f);
    source.channelMode = ChannelMode::automatic;
    input.l = .43f;
    b.run();
    b.port("out").verify(.43f, -.67f);
    output.channelMode = ChannelMode::sum;
    b.run();
    b.port("out").verify(-.12f, -.12f);
    b.port("second").verify(.43f, -.67f);
    output.channelMode = ChannelMode::left;
    b.run();
    b.port("out").verify(.43f, .43f);
    output.channelMode = ChannelMode::right;
    b.run();
    b.port("out").verify(-.67f, -.67f);
}

void physicalInputs() {
    Bench b;
    auto& mic = b.graph.nodes[0];
    auto& speakers = b.graph.nodes[2];
    mic.device = "capture:interface";
    // A legacy one-channel graph must not average before a side selection.
    mic.channels = speakers.channels = 1;
    mic.channelMode = ChannelMode::left;
    b.start();
    auto& input = b.port(mic.device);
    auto& meter = b.plan->params("source").meter;
    input.l = .76f;
    input.r = 0;
    b.run();
    b.port("out").verify(.76f, .76f);
    near(meter.inputPeak[0].exchange(0), .76f);
    near(meter.inputPeak[1].exchange(0), 0);
    near(meter.peak[1].exchange(0), .76f);
    input.l = 0;
    input.r = -.67f;
    mic.channelMode = ChannelMode::right;
    b.run();
    b.port("out").verify(-.67f, -.67f);
    near(meter.inputPeak[0].exchange(0), 0);
    near(meter.inputPeak[1].exchange(0), .67f);
    mic.channelMode = ChannelMode::automatic;
    b.run();
    b.port("out").verify(-.335f, -.335f);
    input.l = .67f;
    b.run();
    b.port("out").verify(0, 0);
    input.r = input.l;
    b.strip().pan = 100;
    speakers.channelMode = ChannelMode::right;
    b.run();
    b.port("out").verify(.67f, .67f);
}

void foldInsert(int rate) {
    Bench b;
    b.graph.nodes.push_back(destination("insert"));
    b.graph.wires.push_back({"tap", "strip", "insert", "after:mono"});
    auto& n = b.strip();
    n.rate = rate;
    n.slots.push_back({"mono", "mono"});
    n.invert = true;
    n.db = -60;
    b.start();
    auto& p = n.slots[0];
    b.run();
    b.port("insert").verify(.5f, .5f);
    b.port("pre").verify(-.5f, -.5f);
    b.port("out").verify(0, 0);
    p.params.mode = 1;
    b.run();
    b.port("insert").verify(.8f, .8f);
    p.params.mode = 2;
    b.run();
    b.port("insert").verify(.2f, .2f);
    n.bypass = true;
    b.run();
    b.port("insert").verify(.8f, .2f);
    b.port("out").verify(.8f, .2f);
    expect(!b.plan->plugin("mono").bypass, "mixer bypass changed plugin state");
    n.bypass = false;
    b.run();
    b.port("pre").verify(-.2f, -.2f);
    p.bypass = true;
    b.run();
    b.port("insert").verify(.8f, .2f);
    b.port("pre").verify(-.8f, -.2f);
}

void dynamics(int rate) {
    Bench b;
    auto& n = b.strip();
    n.rate = rate;
    n.slots.push_back({"dynamics", "gate"});
    auto& slot = n.slots.front();
    auto& p = slot.params;
    p.gateThreshold = -1;
    p.release = 5;
    p.hold = 50;
    b.start();
    b.run(60);
    b.port("out").verify(0, 0);
    p.gateThreshold = -24;
    b.run(60);
    b.port("out").verify(.8f, .2f);
    p.gateThreshold = -1;
    b.run(4);
    b.port("out").verify(.8f, .2f);
    b.run(50);
    b.port("out").verify(0, 0);

    slot.type = "duck";
    p.duckThreshold = -30;
    p.depth = 6;
    p.ratio = 10;
    b.start();
    b.run(100);
    b.port("out").verify(.8f * gain(-6), .2f * gain(-6));
    p.ratio = 1;
    b.run(80);
    b.port("out").verify(.8f, .2f);
    p.ratio = 2;
    p.depth = 50;
    b.run(80);
    const float expected = std::sqrt(gain(-30) / .8f);
    b.port("out").verify(.8f * expected, .2f * expected);

    slot.type = "limit";
    p.input = 12;
    p.ceiling = -6;
    p.limiterRelease = 5;
    b.start();
    b.run();
    b.port("out").verify(gain(-6), gain(-6) * .25f);
    p.ceiling = -12;
    b.run();
    b.port("out").verify(gain(-12), gain(-12) * .25f);
    p.input = -12;
    b.run(60);
    b.port("out").verify(.8f * gain(-12), .2f * gain(-12));
}

struct SlowEffect final : Effect {
    int calls{};
    DelayLine line;
    SlowEffect() { line.prepare(latency()); }
    int latency() const noexcept override { return 733; }
    void process(Block& io, int n, std::span<Auxiliary>) noexcept override {
        ++calls;
        line.apply(io, n);
        for (auto& channel : io.data)
            for (int i = 0; i < n; ++i) channel[i] *= 10;
    }
};
void wholeRack() {
    Bench b;
    auto& n = b.strip();
    n.slots.push_back({"vst", "slow"});
    n.db = -20;
    SlowEffect* effect{};
    b.start([&](Slot&, int, int) {
        auto fx = std::make_unique<SlowEffect>();
        effect = fx.get();
        return fx;
    });
    b.run(15);
    b.port("out").verify(.8f, .2f);
    n.bypass = true;
    b.run(1);
    // One fade over the entire rack. No spike between gain x10 and fader /10.
    for (int i = 0; i < 240; ++i) near(b.port("out").last[0][i], .8f);
    b.run(3);
    const auto calls = effect->calls;
    b.port("input").l = b.port("input").r = 0;
    b.run(3);
    b.port("out").verify(.8f, .2f);
    b.run(3);
    b.port("out").verify(0, 0);
    expect(effect->calls == calls, "bypassed insert is still running");
    n.bypass = false;
    for (int j = 0; j < 10; ++j) {
        b.run(1);
        for (int i = 0; i < 240; ++i) near(b.port("out").last[0][i], 0);
    }
    expect(effect->calls > calls, "insert was not restarted");
}

void concurrentSolo() {
    Bench b;
    b.graph.nodes.push_back({"parallel"});
    b.graph.wires.push_back({"branch", "source", "parallel"});
    b.graph.wires.push_back({"mix", "parallel", "out"});
    b.strip().solo = true;
    b.start();
    b.run();
    auto other = b.graph;
    other.nodes[1].solo = false;
    other.nodes.back().solo = true;
    // The two paths are identical. A torn update would briefly double or
    // drop their sum while rapidly switching the soloed member.
    std::atomic<bool> ready{};
    std::jthread writer([&](std::stop_token stop) {
        do {
            b.plan->setControls(other);
            b.plan->setControls(b.graph);
            ready.store(true, std::memory_order_release);
        } while (!stop.stop_requested());
    });
    while (!ready.load(std::memory_order_acquire)) std::this_thread::yield();
    for (int i = 0; i < 1200; ++i) {
        b.engine.process(127);
        b.port("out").verify(.8f, .2f);
    }
}

void concurrentEdits() {
    // Both settings leave a half-scale signal untouched. A torn edit
    // combining the lower threshold with the higher ratio would compress it.
    Slot slot{"dyn", "duck"};
    auto& a = slot.params;
    a.duckThreshold = -60;
    a.ratio = 1;
    a.attack = .1f;
    auto b = a;
    b.duckThreshold = 0;
    b.ratio = 20;
    auto fx = builtin(slot, clockRate, 2);
    std::atomic<bool> ready{};
    std::jthread writer([&](std::stop_token stop) {
        do {
            fx->setParams(a);
            fx->setParams(b);
            ready.store(true, std::memory_order_release);
        } while (!stop.stop_requested());
    });
    while (!ready.load(std::memory_order_acquire)) std::this_thread::yield();
    Block block;
    for (auto& channel : block.data) channel.fill(.5f);
    for (int i = 0; i < 10000; ++i) fx->process(block, 64, {});
    writer.request_stop();
    writer.join();
    near(block[0][0], .5f);
    near(block[1][63], .5f);
    b.duckThreshold = -60;
    fx->setParams(b);
    fx->process(block, 240, {});
    near(block[0][239], .5f * gain(-b.depth));
}

void invalidEdits() {
    Bench b;
    b.strip().slots.push_back({"x", "mono"});
    b.start();
    const auto reject = [&](auto change) {
        auto g = b.graph;
        g.nodes.front().db = 6;
        change(g.nodes[1]);
        try {
            b.plan->setControls(g);
        } catch (const GraphError&) {
            near(b.plan->params("source").db, 0.f);
            return;
        }
        throw std::runtime_error("invalid parameter accepted");
    };
    reject([](Node& n) { n.pan = NAN; });
    reject([](Node& n) { n.width = 100.1f; });
    reject([](Node& n) { n.channelMode = ChannelMode::left; });
    reject([](Node& n) { n.slots[0].params.mode = .5f; });
    reject([](Node& n) { n.slots[0].params.mode = 3; });
    reject([](Node& n) { n.slots[0].params.mode = INFINITY; });
    Slot removed{"x", "width"};
    expect(!builtin(removed, 48000, 2), "retired insert still available");
}
} // namespace

int main() {
    try {
        for (const int rate : {44100, 48000}) {
            stereo(rate);
            sendLevels(rate);
            reopenSends(rate);
            foldInsert(rate);
            dynamics(rate);
        }
        monoMixer();
        soloRouting();
        soloSidechain();
        channelMapping();
        physicalInputs();
        wholeRack();
        concurrentSolo();
        concurrentEdits();
        invalidEdits();
        std::cout << checks << " mixer, device and insert checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << " after " << checks << " checks\n";
        return 1;
    }
}
