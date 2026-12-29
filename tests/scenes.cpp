// SPDX-License-Identifier: AGPL-3.0-only
#include "Session.h"
#include <chrono>
#include <iostream>

using namespace kotoa;
using namespace std::chrono_literals;
namespace {
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #condition);    \
    } while (false)

struct Fixture {
    juce::DynamicLibrary module;
    Value description;
    explicit Fixture(const File& file) : module(file.getFullPathName()) {
        auto result = Plugins::probe(file);
        CHECK(result.size() == 1);
        description = result[0];
    }
    std::array<int, 3> counts() {
        auto count = [&](const char* name) {
            auto get = module.getFunction<int()>(name);
            CHECK(get);
            return get();
        };
        return {count("instanceCount"), count("prepareCount"), count("stateLoadCount")};
    }
};

Value makeScene(const File& root, const Value& catalog, const char* id, int mode, float gain2, float gain3) {
    auto scene = juce::JSON::parse(R"json(
        {"backend":"cable","nodes":[
          {"id":"in","kind":"source","device":"capture:fake","channels":2,"rate":48000,"slots":[],"db":0,"mute":false},
          {"id":"mix","kind":"mixer","channels":2,"rate":48000,"slots":[
            {"id":"mono","type":"mono","buses":[],"bypass":false},
            {"id":"v2","buses":[],"bypass":false},
            {"id":"v3","buses":[],"bypass":false}],"db":0,"mute":false},
          {"id":"out","kind":"destination","device":"render:fake","channels":2,"rate":48000,"slots":[],"db":0,"mute":false}],
         "wires":[{"id":"i","from":"in","to":"mix","tap":"post"},{"id":"o","from":"mix","to":"out","tap":"post"}]}
    )json");
    put(scene, "id", id);
    auto& rack = *scene["nodes"][1]["slots"].getArray();
    put(rack.getReference(0), "params", object({{"mode", mode}}));
    for (int i = 0; i < 2; ++i) put(rack.getReference(i + 1), "type", catalog[i]["effect"]["type"]);

    // The same slot IDs and formats, but different opaque snapshots on disk.
    Plugins host(root, [](const Value&) {});
    Plan plan(
        parseScene(scene), [](const Id&, Kind) { return std::make_shared<Endpoint>(); },
        [&](Slot& s, int rate, int channels) { return host.create(s, rate, channels, id); });
    for (const auto& key : {"v2", "v3"}) {
        auto* fx = dynamic_cast<Vst*>(plan.plugin(key).effect.get());
        CHECK(fx && !fx->processor->getParameters().isEmpty());
        fx->processor->getParameters()[0]->setValueNotifyingHost(Id(key) == "v2" ? gain2 : gain3);
    }
    CHECK(host.save(&plan, id));
    return scene;
}

struct Audio {
    std::vector<HardwareInfo> devices{{"capture:fake", Kind::source, "Input"},
                                      {"render:fake", Kind::destination, "Output"}};
    int opens = 0;
    Port *in = nullptr, *out = nullptr;
    DeviceAccess access() {
        return {[this] { return devices; },
                [this](Port& port, const HardwareInfo& info) {
                    ++opens;
                    port.shutdown();
                    port.boundEndpoint = info.id;
                    port.disconnected = false;
                    port.ready = port.running = true;
                    (info.kind == Kind::source ? in : out) = &port;
                }};
    }
    void expect(float level) {
        CHECK(in && out && in->ready && out->ready);
        ClockFifo::Pair input[1200], output[240];
        std::fill_n(input, 1200, ClockFifo::Pair{.5f, -.25f});
        out->fifo.discard();
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        float last = 0;
        int stable = 0;
        while (std::chrono::steady_clock::now() < deadline) {
            if (in->fifo.fill() < 1500) in->fifo.push(input, 1200);
            if (out->fifo.fill() > 900) {
                out->fifo.take(output, 240);
                for (const auto [l, r] : output) {
                    last = l;
                    if (std::abs(l - level) < .0001f && std::abs(r - level) < .0001f) {
                        if (++stable >= 720) return;
                    } else
                        stable = 0;
                }
            }
            std::this_thread::sleep_for(1ms);
        }
        std::cerr << "Expected " << level << ", last output " << last << "\n";
        CHECK(false);
    }
};

void testConnections() {
    std::atomic<bool> panic{};
    Audio audio;
    Devices devices(panic, audio.access());
    const Graph graph{
        {{"in", Kind::source, 48000, 2, "capture:fake"}, {"out", Kind::destination, 48000, 2, "render:fake"}},
        {}};
    const auto in = devices.bind("capture:fake", Kind::source);
    const auto out = devices.bind("render:fake", Kind::destination);
    devices.refresh();
    for (auto mode : {Backend::cable, Backend::banana}) {
        devices.activate(graph, mode, mode == Backend::cable ? "A" : "B");
        CHECK(!in->ready && !out->ready);
        devices.resume(in->id);
        devices.resume(out->id);
    }
    devices.activate(graph, Backend::cable, "A");
    CHECK(in->ready && out->ready && audio.opens == 4);
    const auto saved = devices.startupState();
    CHECK(saved["open"].size() == 2 && saved["scenes"].size() == 1);
    devices.holdAll();
    auto corrupt = saved.clone();
    corrupt["scenes"][0]["open"][0].getDynamicObject()->removeProperty("created");
    CHECK(!devices.restore(corrupt));
    CHECK(!in->ready && !out->ready && audio.opens == 4);

    // Offline at startup, plugged in before visiting B for the first time.
    audio.devices.pop_back();
    devices.refresh();
    CHECK(devices.restore(saved));
    CHECK(in->ready && !out->ready && audio.opens == 5);
    audio.devices.push_back({"render:fake", Kind::destination, "Output"});
    devices.refresh();
    devices.activate(graph, Backend::banana, "B");
    CHECK(in->ready && !out->ready && audio.opens == 5);
    // Removing the last reference and adding it back is a new binding.
    devices.activate({}, Backend::banana, "B");
    devices.activate(graph, Backend::banana, "B");
    CHECK(!in->ready && !out->ready);

    // Legacy profiles only authorise the scene they were saved in.
    auto legacy = saved.clone();
    legacy.getDynamicObject()->removeProperty("scenes");
    devices.holdAll();
    devices.activate(graph, Backend::cable, "A");
    CHECK(devices.restore(legacy) && in->ready && out->ready);
    devices.activate(graph, Backend::banana, "B");
    CHECK(!in->ready && !out->ready);
}

void run(const File& root, const File& vst2, const File& vst3) {
    CHECK(root.createDirectory().wasOk());
    Fixture old(vst2), modern(vst3);
    auto catalog = array(), paths = array();
    catalog.append(old.description);
    catalog.append(modern.description);
    paths.append(vst2.getParentDirectory().getFullPathName());
    CHECK(root.getChildFile("vst-paths.json").replaceWithText(json(paths)));
    CHECK(root.getChildFile("catalog.json").replaceWithText(json(catalog)));
    auto a = makeScene(root, catalog, "A", 1, .25f, .5f);
    auto b = makeScene(root, catalog, "B", 2, .5f, .75f);
    constexpr float leftA = .5f * .25f * .5f, rightB = -.25f * .5f * .75f;
    int ack = 0, errors = 0;
    const auto post = [&](const Value& m) {
        if (m["type"] == "ack") {
            ++ack;
            CHECK(m["faults"].getDynamicObject()->getProperties().size() == 0);
        }
        if (m["type"] == "error" || m["type"] == "reject") {
            ++errors;
            std::cerr << json(m) << "\n";
        }
    };
    const auto sync = [&](Session& s, const Value& scene) {
        const int tx = ack + 1;
        s.command(object({{"type", "sync"}, {"scene", scene}, {"tx", tx}}));
        CHECK(ack == tx);
    };
    auto resume = [](Session& s) {
        for (auto id : {"capture:fake", "render:fake"}) s.command(object({{"type", "resume"}, {"id", id}}));
    };
    auto prepare = [](Session& s, const Value& scene) {
        s.command(object({{"type", "prepareScene"}, {"scene", scene}}));
    };
    {
        Audio audio;
        Session session(root, post, false, true, audio.access());
        session.command(object({{"type", "ready"}}));
        const auto before2 = old.counts(), before3 = modern.counts();
        sync(session, a);
        prepare(session, b);
        const auto after2 = old.counts(), after3 = modern.counts();
        for (int i = 0; i < 3; ++i) {
            CHECK(after2[i] > before2[i]);
            CHECK(after3[i] > before3[i]);
        }
        CHECK(!audio.opens && ack == 1);
        resume(session);
        audio.expect(leftA);
        sync(session, b);
        CHECK(!audio.in->ready && !audio.out->ready);
        resume(session);
        audio.expect(rightB);
        CHECK(audio.opens == 4);
        const auto input = audio.in, output = audio.out;
        for (int i = 0; i < 5; ++i) {
            sync(session, a);
            audio.expect(leftA);
            sync(session, b);
            audio.expect(rightB);
        }
        // Coalesced publications, live edits to stock parameters and
        // bypassing one insert must not replace either VST instance.
        for (int i = 0; i < 50; ++i) sync(session, i % 2 ? a : b);
        audio.expect(leftA);
        auto changed = a.clone();
        auto& slots = *changed["nodes"][1]["slots"].getArray();
        put(slots.getReference(0), "params", object({{"mode", 2}}));
        put(slots.getReference(2), "bypass", true);
        sync(session, changed);
        audio.expect(-.25f * .25f);
        sync(session, b);
        audio.expect(rightB);
        sync(session, changed);
        audio.expect(-.25f * .25f);
        CHECK(audio.opens == 4 && input == audio.in && output == audio.out);
        CHECK(old.counts() == after2 && modern.counts() == after3);
        CHECK(!errors && session.shutdown());
    }
    {
        // Reload both scenes from a clean shutdown, then verify local stops,
        // replug protection, a deleted scene and suspend all revoke consent.
        Audio audio;
        Session session(root, post, false, true, audio.access());
        session.command(object({{"type", "ready"}}));
        sync(session, a);
        prepare(session, b);
        audio.expect(leftA);
        sync(session, b);
        audio.expect(rightB);
        CHECK(audio.opens == 2);
        session.command(object({{"type", "hold"}, {"id", "capture:fake"}}));
        sync(session, a);
        audio.expect(leftA);
        sync(session, b);
        CHECK(!audio.in->ready && audio.out->ready);
        resume(session);
        audio.devices.pop_back();
        session.command(object({{"type", "refresh"}}));
        audio.devices.push_back({"render:fake", Kind::destination, "Output"});
        session.command(object({{"type", "refresh"}}));
        sync(session, a);
        CHECK(audio.in->ready && !audio.out->ready);
        session.command(object({{"type", "deleteStates"}, {"scene", b}}));
        sync(session, b);
        CHECK(!audio.in->ready && !audio.out->ready);
        resume(session);
        session.suspend("test");
        sync(session, a);
        CHECK(session.muted() && !audio.in->ready && !audio.out->ready);
        CHECK(!errors && session.shutdown());
    }
    {
        Audio audio;
        Value rejected;
        Session session(
            root,
            [&](const Value& m) {
                if (m["type"] == "reject")
                    rejected = m;
                else
                    post(m);
            },
            false, true, audio.access());
        session.command(object({{"type", "ready"}}));
        sync(session, a);
        session.command(object({{"type", "panic"}, {"value", false}}));
        resume(session);
        auto copy = a.clone();
        auto saveAs = [&](const char* id) {
            put(copy, "id", id);
            session.command(
                object({{"type", "sync"}, {"tx", ack + 1}, {"copyFrom", "A"}, {"scene", copy.clone()}}));
        };
        const auto before = ack;
        // B already has a state file. Never overwrite it or switch to a
        // half-copied graph when writing a new snapshot fails.
        saveAs("B");
        CHECK(int(rejected["tx"]) == before + 1 && ack == before);
        audio.expect(leftA);
        saveAs("C");
        CHECK(ack == before + 1 && !audio.in->ready && !audio.out->ready);
        resume(session);
        audio.expect(leftA);
        sync(session, a);
        audio.expect(leftA);
        CHECK(!errors && session.shutdown());
    }
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc != 3) return 2;
    auto root =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Kotoa scenes " + juce::Uuid().toString());
    try {
        testConnections();
        run(root, File(argv[1]), File(argv[2]));
        CHECK(root.deleteRecursively());
        std::cout << "Independent VST2/VST3 and stock states, device reuse and scene recall passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        root.deleteRecursively();
        return 1;
    }
}
