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
    int snapshots() {
        auto get = module.getFunction<int()>("snapshotCount");
        CHECK(get);
        return get();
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

    put(rack.getReference(1), "format", "VST2");
    put(rack.getReference(2), "format", "VST3");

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

void testPool(const File& root, const Value& scene, Fixture& vst2, Fixture& vst3) {
    Plugins host(root, [](const Value&) {});
    Racks pool(host);
    auto graph = parseScene(scene);
    auto& strip = graph.nodes[1];
    auto retrieve = [](const Racks::Rack& rack, Slot slot) {
        auto effect = Racks::bind(rack, slot);
        CHECK(effect && slot.error.empty());
        return effect;
    };
    auto a = pool.prepare("A", graph, {}, false);
    Racks::recall(a);
    auto first = retrieve(a, strip.slots[1]);
    auto second = retrieve(a, strip.slots[2]);
    auto& fx = dynamic_cast<Vst&>(*first);
    auto* gain = fx.processor->getParameters()[0];
    auto expect = [&](float value) {
        Block input;
        input[0].fill(1.f);
        input[1].fill(1.f);
        fx.process(input, 32, {});
        CHECK(input[0][31] == value && input[1][31] == value);
    };
    expect(.25f);
    // Editor closed at an intermediate setting, then edited back to the
    // original before switching. The dormant state must win on restart.
    gain->setValueNotifyingHost(.375f);
    CHECK(fx.snapshot(host.stateFile("A", strip.slots[1])));
    gain->setValueNotifyingHost(.25f);
    Racks::capture(a);
    CHECK(Racks::save(a));
    auto reverted = pool.prepare("A", graph, {}, false);
    Racks::recall(reverted);
    expect(.25f);
    const auto start2 = vst2.counts(), start3 = vst3.counts();
    auto b = pool.prepare("fresh", graph, {}, false);
    CHECK(first == retrieve(b, strip.slots[1]));
    CHECK(second == retrieve(b, strip.slots[2]));
    CHECK(retrieve(a, strip.slots[0]) == retrieve(b, strip.slots[0]));
    Racks::recall(b);
    expect(.5f); // A newly inserted plug-in gets factory settings.
    gain->setValueNotifyingHost(.625f);
    auto& modern = dynamic_cast<Vst&>(*second);
    auto* modernGain = modern.processor->getParameters()[0];
    modernGain->setValueNotifyingHost(.25f);
    // Immediate switch: no intervening audio block for VST3 to flush its queue.
    Racks::capture(b);
    Racks::recall(a);
    expect(.25f);
    CHECK(modernGain->getValue() == .5f);
    Racks::recall(b);
    expect(.625f);
    CHECK(modernGain->getValue() == .25f);
    CHECK(vst2.counts() == start2 && vst3.counts() == start3);

    // Simulate a vendor editor changing a value outside the parameter list.
    const auto trim = vst2.module.getFunction<void(void*, float)>("setHiddenTrim");
    CHECK(trim);
    fx.markEdited(); // Opening a native editor invalidates the cached snapshot.
    trim(fx.processor->getVSTClient()->getAEffectPtr(), .5f);
    Racks::capture(b);
    Racks::recall(a);
    expect(.25f);
    Racks::recall(b);
    expect(.3125f);
    CHECK(vst2.counts()[0] == start2[0] && vst2.counts()[1] == start2[1]);
    CHECK(vst2.counts()[2] == start2[2] + 2);
    Racks::recall(a);
    CHECK(Racks::save(b)); // Persist the dormant scene while the same instances run A.
    auto restored = pool.prepare("fresh", graph, {}, false);
    Racks::recall(restored);
    expect(.3125f);
    CHECK(modernGain->getValue() == .25f);

    // A damaged file must never make a new scene inherit the last sound.
    for (int i : {1, 2}) {
        const auto file = host.stateFile("broken", strip.slots[i]);
        CHECK(file.replaceWithText("incomplete preset"));
    }
    auto damaged = pool.prepare("broken", graph, {}, false);
    for (int i : {1, 2}) {
        auto slot = strip.slots[i];
        CHECK(!Racks::bind(damaged, slot) && slot.error == "插件状态文件无效或无法读取");
    }
    expect(.3125f);

    // The second instance is necessary only when the two slots coexist.
    auto duplicate = strip.slots[1];
    duplicate.id = "extra";
    strip.slots.insert(strip.slots.begin(), duplicate);
    auto two = pool.prepare("A", graph, a, false);
    CHECK(first == retrieve(two, strip.slots[2]));
    CHECK(first != retrieve(two, duplicate));
    auto renamed = graph;
    renamed.nodes[1].slots[2].id = "other";
    auto another = pool.prepare("another", renamed, {}, false);
    CHECK(retrieve(another, duplicate) != retrieve(another, renamed.nodes[1].slots[2]));
    CHECK(vst2.counts()[0] == start2[0] + 1 && vst2.counts()[1] == start2[1] + 1);
    CHECK(vst3.counts() == start3);
    std::weak_ptr<Effect> unused = retrieve(two, duplicate);
    Racks::recall(two);
    dynamic_cast<Vst&>(*retrieve(two, duplicate)).processor->getParameters()[0]->setValueNotifyingHost(.125f);
    Racks::capture(two);
    Racks::recall(another);
    two.erase("v2");
    another.erase("other");
    CHECK(retrieve(two, duplicate) != retrieve(another, duplicate));
    Racks::trim({{"now", another}, {"later", two}}, "now");
    CHECK(unused.expired() && retrieve(two, duplicate) == first && retrieve(another, duplicate) == first);
    expect(.5f);
    Racks::recall(two);
    expect(.125f);
    Racks::recall(another);
    expect(.5f);

    // Format and bus incompatibilities must never borrow the live instance.
    auto format = parseScene(scene);
    auto& mixer = format.nodes[1];
    mixer.slots = {strip.slots.back()};
    auto& slot = mixer.slots.front();
    mixer.channels = 1;
    auto mono = pool.prepare("mono", format, {}, false);
    mixer.channels = 2;
    mixer.rate = 44100;
    auto resampled = pool.prepare("resampled", format, {}, false);
    CHECK(second != retrieve(mono, slot) && second != retrieve(resampled, slot));
    CHECK(retrieve(mono, slot) != retrieve(resampled, slot));
    CHECK(vst3.counts()[0] == start3[0] + 2);
    mixer.rate = 48000;
    slot.buses = {{1, 2}};
    auto unsupported = pool.prepare("aux", format, {}, false);
    CHECK(!Racks::bind(unsupported, slot) && !slot.error.empty());
}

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
    devices.activate(graph, Backend::cable, "A");
    devices.activate(graph, Backend::none, "A");
    CHECK(in->ready && out->ready);
    audio.devices.back().role = EndpointRole::cableSend;
    devices.refresh();
    CHECK(in->ready && out->ready);
    devices.activate(graph, Backend::cable, "A");
    CHECK(in->ready && !out->ready);
}

void run(const File& root, const File& vst2, const File& vst3) {
    CHECK(root.createDirectory().wasOk());
    Fixture old(vst2), modern(vst3);
    auto catalog = array(), paths = array();
    catalog.append(old.description);
    catalog.append(modern.description);
    paths.append(vst2.getParentDirectory().getFullPathName());
    CHECK(root.getChildFile("vst-paths.json")
              .replaceWithText(json(object({{"vst2Enabled", true}, {"folders", paths}}))));
    CHECK(root.getChildFile("catalog.json").replaceWithText(json(catalog)));
    auto a = makeScene(root, catalog, "A", 1, .25f, .5f);
    auto b = makeScene(root, catalog, "B", 2, .875f, .375f);
    testPool(root, a, old, modern);
    // The mock VST3 has a 0.01 step. Recall the plug-in's actual value
    // (0.38), even though the editor requested 0.375.
    constexpr float leftA = .5f * .25f * .5f, rightB = -.25f * .875f * .38f;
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
        prepare(session, b);
        for (int i = 0; i < 100; ++i) {
            auto other = a.clone();
            put(other, "id", "extra-" + Text(i));
            auto& slots = *other["nodes"][1]["slots"].getArray();
            for (int j = 0; j < slots.size(); ++j)
                put(slots.getReference(j), "id", "slot-" + Text(i) + "-" + Text(j));
            prepare(session, other);
        }
        sync(session, a);
        const auto after2 = old.counts(), after3 = modern.counts();
        for (int i = 0; i < 2; ++i) {
            CHECK(after2[i] == before2[i] + 1);
            CHECK(after3[i] == before3[i] + 1);
        }
        CHECK(after2[2] > before2[2] && after3[2] > before3[2]);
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
        const auto reads2 = old.snapshots(), reads3 = modern.snapshots();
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
        CHECK(old.snapshots() == reads2 && modern.snapshots() == reads3);
        CHECK(!errors && session.shutdown());
    }
    {
        // Disable an active legacy processor without reconnecting hardware
        // or touching the VST3 instance. The preference applies to warm
        // scenes, persists after shutdown, and leaves both presets intact.
        Audio audio;
        Value faults, reported;
        Session session(
            root,
            [&](const Value& msg) {
                if (msg["type"] == "catalog") reported = msg;
                if (msg["type"] == "ack") faults = msg["faults"];
                if (msg["type"] == "error" || msg["type"] == "reject") post(msg);
            },
            false, true, audio.access());
        session.command(object({{"type", "ready"}}));
        prepare(session, b);
        session.command(object({{"type", "sync"}, {"scene", a}}));
        audio.expect(leftA);
        const auto active2 = old.counts(), active3 = modern.counts();
        session.command(object({{"type", "setVst2Enabled"}, {"value", false}}));
        CHECK(!bool(reported["vst2Enabled"]) && reported["list"].size() == 1);
        CHECK(faults["v2"].toString().startsWith("VST2") && !faults.hasProperty("v3"));
        audio.expect(.25f);
        session.command(object({{"type", "sync"}, {"scene", b}}));
        audio.expect(-.25f * .38f);
        CHECK(old.counts() == active2);
        for (int cycle = 1; cycle <= 3; ++cycle) {
            // Re-enabling with B active must leave B's preset in the one
            // shared processor even though A is prepared in this same pass.
            session.command(object({{"type", "setVst2Enabled"}, {"value", true}}));
            CHECK(bool(reported["vst2Enabled"]) && reported["list"].size() == 2);
            CHECK(!faults.hasProperty("v2") && !faults.hasProperty("v3"));
            audio.expect(rightB);
            const auto restored = old.counts();
            CHECK(restored[0] == active2[0] + cycle);
            session.command(object({{"type", "sync"}, {"scene", a}}));
            audio.expect(leftA);
            session.command(object({{"type", "sync"}, {"scene", b}}));
            audio.expect(rightB);
            CHECK(old.counts() == restored && modern.counts() == active3);
            session.command(object({{"type", "setVst2Enabled"}, {"value", false}}));
            audio.expect(-.25f * .38f);
            CHECK(old.counts() == restored);
        }
        session.command(object({{"type", "sync"}, {"scene", a}}));
        audio.expect(.25f);
        CHECK(audio.opens == 2 && modern.counts() == active3);
        CHECK(!errors && session.shutdown());
    }
    {
        Audio audio;
        const auto disabled = old.counts();
        Session session(
            root,
            [&](const Value& msg) {
                if (msg["type"] == "error" || msg["type"] == "reject") post(msg);
            },
            false, true, audio.access());
        session.command(object({{"type", "ready"}}));
        prepare(session, b);
        session.command(object({{"type", "sync"}, {"scene", a}}));
        audio.expect(.25f);
        CHECK(old.counts() == disabled);
        const auto active3 = modern.counts();
        session.command(object({{"type", "setVst2Enabled"}, {"value", true}}));
        audio.expect(leftA);
        CHECK(old.counts()[0] == disabled[0] + 1);
        const auto restored2 = old.counts();
        session.command(object({{"type", "sync"}, {"scene", b}}));
        audio.expect(rightB);
        session.command(object({{"type", "sync"}, {"scene", a}}));
        audio.expect(leftA);
        CHECK(audio.opens == 2 && old.counts() == restored2 && modern.counts() == active3);
        CHECK(!errors && session.shutdown());
    }
    {
        // Reload both scenes from a clean shutdown, then verify local stops,
        // replug protection, a deleted scene and suspend all revoke consent.
        Audio audio;
        Session session(root, post, false, true, audio.access());
        session.command(object({{"type", "ready"}}));
        prepare(session, b);
        sync(session, a);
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
        // A plug-in can silently refuse a valid state. Reject the switch,
        // keep A's live ports, restore affected processors, and allow retry.
        auto ignore = old.module.getFunction<void()>("ignoreNextState");
        CHECK(ignore);
        auto refused = b.clone();
        put(refused, "id", "fresh"); // Contains an opaque trim saved by testPool.
        ignore();
        session.command(object({{"type", "sync"}, {"scene", refused}, {"tx", 500}}));
        CHECK(int(rejected["tx"]) == 500 && !session.muted());
        audio.expect(leftA);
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
