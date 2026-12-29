// SPDX-License-Identifier: AGPL-3.0-only
#include "Graph.h"
#include <cstdlib>
#include <iostream>
#include <map>

using namespace kotoa;
namespace {
constexpr int pulseAt = 2048;
constexpr int lag = 137;
struct Peak {
    int at = -1;
    float height = 0;
    void read(const Channel& data, int n, int offset) {
        for (int i = 0; i < n; ++i)
            if (std::abs(data[i]) > height) {
                height = std::abs(data[i]);
                at = i + offset;
            }
    }
};
struct Port : Endpoint {
    int offset = 0;
    Peak peak;
    void read(Block& input, int n, std::uint64_t clock) noexcept override {
        if (clock <= pulseAt && pulseAt < clock + n)
            input[0][pulseAt - clock] = input[1][pulseAt - clock] = 1;
    }
    void write(const Block& output, int n) noexcept override {
        peak.read(output[0], n, offset);
        offset += n;
    }
};
// This insert reports exactly the lookahead it actually applies.
struct Lookahead : Effect {
    int latency() const noexcept override { return lag; }
    std::array<float, lag> previous{};
    int at = 0;
    void process(Block& io, int n, std::span<Auxiliary>) noexcept override {
        for (int i = 0; i < n; ++i) {
            std::swap(previous[at], io[0][i]);
            io[1][i] = io[0][i];
            at = (at + 1) % lag;
        }
    }
};
struct Probe : Effect {
    int offset = 0;
    Peak main, key;
    void process(Block& io, int n, std::span<Auxiliary> aux) noexcept override {
        main.read(io[0], n, offset);
        key.read(aux[0].buffer[0], n, offset);
        offset += n;
    }
};
int failures = 0;
void require(bool pass, const char* message) {
    if (!pass) {
        std::cerr << message << "\n";
        ++failures;
    }
}
void run(int rate, bool withInsert, bool bypass, bool swap, bool measure) {
    auto source = Node{"source", Kind::source, 48000, 2, "in"};
    auto sink = [](const Id& id, const Id& device) { return Node{id, Kind::destination, 48000, 2, device}; };
    Node slow{"slow", Kind::mixer, rate}, probe{"probe"};
    if (withInsert) slow.slots.push_back({"lag", "lookahead", bypass});
    probe.slots.push_back({"compare", "probe", false, {{1, 2}}});
    const Id a = swap ? "slow" : "source", b = swap ? "source" : "slow";
    Graph graph{{source,
                 slow,
                 probe,
                 {"sum"},
                 sink("mixed", "mixed"),
                 sink("dry", "dry"),
                 sink("out", "out"),
                 sink("ref1", "shared"),
                 sink("ref2", "shared")},
                {{"input", "source", "slow"},
                 {"key", b, "probe", "post", "compare", 1},
                 {"main", a, "probe"},
                 {"pre", "probe", "dry", "raw"},
                 {"post", "probe", "out"},
                 {"silent", "source", "sum"},
                 {"wet", "slow", "sum"},
                 {"total", "sum", "mixed"},
                 {"ref-a", "source", "ref1"},
                 {"ref-b", "slow", "ref2"}}};
    Engine engine;
    std::map<Id, std::shared_ptr<Port>> ports;
    Probe* detector = nullptr;
    const auto plan = engine.publish(std::make_unique<Plan>(
        graph,
        [&](const Id& key, Kind) {
            auto port = std::make_shared<Port>();
            ports.emplace(key, port);
            return port;
        },
        [&](Slot& slot, int, int) -> std::unique_ptr<Effect> {
            if (slot.id == "lag") return std::make_unique<Lookahead>();
            auto p = std::make_unique<Probe>();
            detector = p.get();
            return p;
        }));
    const int expected =
        pulseAt +
        int(std::round((rate == clockRate ? 0. : Converter::delay * (1. + double(clockRate) / rate)) +
                       (withInsert ? lag * double(clockRate) / rate : 0.)));
    constexpr int lengths[]{23, 240, 37, 256, 511};
    for (int step = 0; step < 22; ++step) engine.process(lengths[step % 5]);
    std::cout << rate << " Hz insert=" << withInsert << " bypass=" << bypass << " swap=" << swap
              << " main=" << detector->main.at - pulseAt << " key=" << detector->key.at - pulseAt
              << " gap=" << std::abs(detector->main.at - detector->key.at)
              << " expected=" << expected - pulseAt << " sum=" << ports.at("mixed")->peak.height
              << " shared=" << ports.at("shared")->peak.height << "\n";
    if (measure) return;
    require(std::abs(detector->main.at - detector->key.at) <= 1, "aux and main are not time aligned");
    require(std::abs(detector->main.at - expected) <= 1, "main impulse at wrong time");
    require(std::abs(ports.at("dry")->peak.at - (swap ? expected : pulseAt)) <= 1, "raw tap overcompensated");
    require(std::abs(ports.at("out")->peak.at - expected) <= 1, "downstream pulse at wrong time");
    for (auto key : {"shared", "mixed"}) {
        require(ports.at(key)->peak.height > 1.52f, "parallel signals failed to sum coherently");
        require(std::abs(ports.at(key)->peak.at - expected) <= 1, "merge at wrong sample");
    }
    require(std::abs(plan->latency("ref1") * 48 - (expected - pulseAt)) < 1.,
            "shared reference delay mismatch");
}
} // namespace
int main(int argc, char**) {
    for (const bool swap : {false, true}) {
        run(48000, true, false, swap, argc > 1);
        run(48000, true, true, swap, argc > 1);
        run(44100, false, false, swap, argc > 1);
        run(44100, true, false, swap, argc > 1);
        run(44100, true, true, swap, argc > 1);
    }
    return failures ? 1 : 0;
}
