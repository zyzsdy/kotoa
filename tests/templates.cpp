// SPDX-License-Identifier: AGPL-3.0-only
#include "Session.h"
#include <iostream>
#include <numbers>

using namespace kotoa;
namespace {
void expect(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

// Drive one actual preset at a time, using the saved endpoint IDs as the
// boundaries. No Windows device is opened, and no samples are exchanged with JS.
struct Probe final : Endpoint {
    double frequency = 0, energy = 0;
    int samples = 0;
    void read(Block& input, int frames, std::uint64_t clock) noexcept override {
        const double step = 2.0 * std::numbers::pi * frequency / clockRate;
        for (int i = 0; i < frames; ++i)
            input[0][i] = input[1][i] = .4f * float(std::sin(step * (clock + i)));
    }
    void write(const Block& data, int frames) noexcept override {
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) energy += double(data[c][i]) * data[c][i];
        samples += 2 * frames;
    }
    double rms() const {
        expect(samples == clockRate, "missing or duplicate destination blocks");
        const auto result = std::sqrt(energy / samples);
        expect(std::isfinite(result), "invalid RMS");
        return result;
    }
};

struct Reading {
    double obs, meeting, phones;
};

Reading measure(const Graph& scene, bool microphone, bool music, bool remote) {
    Engine engine;
    std::unordered_map<Id, std::shared_ptr<Probe>> ports;
    auto connect = [&](const Id& id, Kind) {
        auto& p = ports[id];
        if (!p) p = std::make_shared<Probe>();
        return p;
    };
    engine.publish(std::make_unique<Plan>(scene, connect));
    if (microphone) ports.at("unbound:input")->frequency = 503;
    if (music) ports.at("unbound:process:1")->frequency = 997;
    if (remote) ports.at("unbound:process:2")->frequency = 1709;
    // Let the gate, compressor, fades and FIR history settle before measuring.
    for (int i = 0; i < 100; ++i) engine.process(240);
    for (const auto& [_, p] : ports) {
        p->energy = 0;
        p->samples = 0;
    }
    for (int i = 0; i < 100; ++i) engine.process(240);
    return {ports.at("obs:1")->rms(), ports.contains("mic:1") ? ports.at("mic:1")->rms() : 0.,
            ports.at("unbound:output")->rms()};
}

void run(Graph scene, bool withGuest) {
    std::cout << (withGuest ? "Call" : "Solo") << " preset, RMS [OBS, meeting, phones]\n";
    auto test = [&](const char* name, Reading actual, bool obs, bool meeting, bool phones) {
        std::cout << "  " << name << " [" << actual.obs << ", " << actual.meeting << ", " << actual.phones
                  << "]\n";
        auto matches = [](double level, bool expected) { return expected ? level > .005 : level == 0.; };
        expect(matches(actual.obs, obs), "OBS mix does not match the preset");
        expect(matches(actual.meeting, meeting), "meeting send has a missing signal or a leak");
        expect(matches(actual.phones, phones), "headphone monitor has a missing signal or a leak");
    };
    test("voice", measure(scene, true, false, false), true, withGuest, false);
    const auto bed = measure(scene, false, true, false);
    test("bed", bed, true, false, true);
    if (withGuest) test("guest", measure(scene, false, false, true), true, false, true);

    for (auto& n : scene.nodes)
        if (n.id == "voice") n.mute = true;
    const auto pre = measure(scene, true, true, false);
    test("muted voice, pre-fader key", pre, true, false, true);
    expect(pre.obs < .5 * bed.obs, "pre-fader speech must duck the broadcast mix with the fader muted");
    expect(pre.phones == bed.phones, "the dry monitor must not carry any sidechain gain changes");
    for (auto& w : scene.wires)
        if (w.plugin == "compress") w.tap = "post";
    const auto post = measure(scene, true, true, false);
    test("muted voice, post-fader key", post, true, false, true);
    expect(post.obs == bed.obs && post.phones == bed.phones, "post-fader key did not follow mute");
    std::cout << "  pre-fader ducking " << 20 * std::log10(pre.obs / bed.obs) << " dB\n";
    for (auto& n : scene.nodes)
        if (n.id == "music") n.mute = true;
    test("muted music, raw monitor", measure(scene, false, true, false), false, false, true);
}
} // namespace

int main() {
    try {
        std::string json;
        std::getline(std::cin, json);
        const auto list = juce::JSON::parse(Text::fromUTF8(json.c_str()));
        expect(list.isArray() && list.size() == 2, "expected both templates from the UI");
        run(parseScene(list[0]), true);
        run(parseScene(list[1]), false);
    } catch (const std::exception& error) {
        std::cerr << "Preset audio check failed: " << error.what() << "\n";
        return 1;
    }
}
