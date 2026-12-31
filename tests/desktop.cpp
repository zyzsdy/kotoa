// SPDX-License-Identifier: AGPL-3.0-only
#include "Session.h"
#include "Profile.h"
#include "Updates.h"
#include <iostream>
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

Value simpleScene() {
    return juce::JSON::parse(Text::fromUTF8(R"json(
        {"id":"test","name":"检测",
         "nodes":[
            {"id":"source","kind":"source","channels":2,"rate":48000,"device":"play:1","slots":[],"db":0,"mute":false},
            {"id":"fx","kind":"mixer","channels":2,"rate":44100,"device":"","pinned":true,"slots":[
              {"id":"fold","type":"mono","buses":[],"bypass":false}],"db":0,"mute":false},
            {"id":"out","kind":"destination","channels":2,"rate":48000,"device":"mic:3","slots":[],"db":0,"mute":false}],
         "wires":[{"id":"a","from":"source","to":"fx","tap":"post"},{"id":"b","from":"fx","to":"out","tap":"post"}]}
    )json"));
}
void runMixerEdits() {
    Value ack, reject, mini;
    Session session(
        File::getSpecialLocation(File::currentExecutableFile).getParentDirectory().getChildFile("testdata"),
        [&](const Value& msg) {
            if (msg["type"] == "reject") reject = msg;
            if (msg["type"] == "ack") ack = msg;
            if (msg["type"] == "miniState") mini = msg["scene"];
        },
        true, false);
    auto scene = simpleScene();
    auto& input = scene["nodes"].getArray()->getReference(0);
    put(input, "device", "capture:offline-test");
    put(input, "channelMode", "left");
    auto& n = scene["nodes"].getArray()->getReference(1);
    put(n, "pan", -74);
    put(n, "width", 50);
    put(n, "invert", true);
    put(n, "swap", true);
    put(n, "bypass", false);
    auto& fx = n["slots"].getArray()->getReference(0);
    put(fx, "params", object({{"mode", 1}}));
    const auto graph = parseScene(scene);
    const auto& mixer = graph.nodes.at(1);
    CHECK(graph.nodes.at(0).channelMode == ChannelMode::left);
    CHECK(mixer.pan == -74 && mixer.width == 50 && mixer.invert && mixer.swap && !mixer.bypass);
    CHECK(mixer.slots.at(0).params.mode == 1.f);
    CHECK(!mixer.solo && graph.wires[0].sendLevel == 1 && graph.wires[1].sendLevel == 1);
    auto sync = [&](int tx) {
        session.command(object({{"type", "sync"}, {"tx", tx}, {"scene", scene.clone()}}));
    };
    sync(1);
    CHECK(int(ack["tx"]) == 1 && ack["faults"]["fold"].isVoid());
    put(fx, "params", object({{"mode", 2}}));
    put(n, "bypass", true);
    put(input, "channelMode", "right");
    sync(2);
    CHECK(int(ack["tx"]) == 2 && reject.isVoid());
    put(fx, "params", object({{"mode", 2.1}}));
    sync(3);
    CHECK(int(reject["tx"]) == 3 && reject["path"][0] == "fx");
    put(fx, "params", object({{"mode", 1}, {"other", 2}}));
    sync(4);
    CHECK(int(reject["tx"]) == 4);
    put(fx, "params", object({{"mode", 0}}));
    put(n, "pan", -101);
    sync(5);
    CHECK(int(reject["tx"]) == 5);
    put(n, "pan", 0);
    put(input, "channelMode", "missing");
    sync(6);
    CHECK(int(reject["tx"]) == 6 && reject["path"][0] == "source");
    put(input, "channelMode", "auto");
    put(n, "invert", "false");
    sync(7);
    CHECK(int(reject["tx"]) == 7);
    put(n, "invert", false);
    put(fx, "type", "gate");
    put(fx, "params", object({{"threshold", -70}, {"attack", .1}, {"hold", 0}, {"release", 5}}));
    sync(8);
    CHECK(int(ack["tx"]) == 8);
    auto& wire = scene["wires"].getArray()->getReference(1);
    put(wire, "sendLevel", .375);
    put(n, "solo", true);
    sync(9);
    CHECK(int(ack["tx"]) == 9 && parseScene(mini).nodes[1].solo);
    CHECK(parseScene(mini).wires[1].sendLevel == .375f);
    CHECK(session.setHeld("test", juce::JSON::parse(R"([{"node":"fx","key":"solo","value":0}])")));
    CHECK(!parseScene(mini).nodes[1].solo);
    put(wire, "sendLevel", 0);
    sync(10);
    CHECK(int(ack["tx"]) == 10 && !parseScene(mini).nodes[1].solo);
    CHECK(session.setHeld("test", {}));
    CHECK(parseScene(mini).nodes[1].solo && parseScene(mini).wires[1].sendLevel == 0);
    put(n, "solo", "true");
    sync(11);
    CHECK(int(reject["tx"]) == 11 && reject["path"][0] == "fx");
    put(n, "solo", false);
    put(input, "solo", true);
    sync(12);
    CHECK(int(reject["tx"]) == 12 && reject["path"][0] == "source");
    put(input, "solo", false);
    int tx = 13;
    for (const auto& bad : {Value(-.01), Value(1.00000001), Value("0.5"), Value(false), Value()}) {
        put(wire, "sendLevel", bad);
        sync(tx);
        CHECK(int(reject["tx"]) == tx && reject["path"][0] == "fx" && reject["path"][1] == "out");
        ++tx;
    }
    session.miniState(false);
    CHECK(parseScene(mini).nodes[1].solo && parseScene(mini).wires[1].sendLevel == 0);
    put(wire, "sendLevel", 1);
    put(scene, "loudnessSource", "out");
    put(scene, "miniMixers", array());
    sync(++tx);
    CHECK(int(ack["tx"]) == tx && session.pins() == 0 && session.monitoring());
    CHECK(mini["loudnessSource"] == "out" && mini["miniMixers"].isArray());
    put(n, "pinned", false);
    put(scene, "miniMixers", juce::JSON::parse(R"(["fx"])"));
    sync(++tx);
    CHECK(int(ack["tx"]) == tx && session.pins() == 1);
    for (const auto* bad : {R"(["fx","fx"])", R"(["source"])", R"(["out"])", R"(["gone"])", "false"}) {
        put(scene, "miniMixers", juce::JSON::parse(bad));
        sync(++tx);
        CHECK(int(reject["tx"]) == tx && session.pins() == 1);
    }
    put(scene, "miniMixers", array());
    for (const auto& bad : {Value("source"), Value("gone"), Value(2), Value()}) {
        put(scene, "loudnessSource", bad);
        sync(++tx);
        CHECK(int(reject["tx"]) == tx && session.pins() == 1);
    }
    put(scene, "loudnessSource", "");
    sync(++tx);
    CHECK(int(ack["tx"]) == tx && !session.monitoring());
}
void runSession() {
    Value ack, reject, devices, meters, err, safety, mini, loudness;
    auto post = [&](const Value& msg) {
        const auto type = str(msg["type"]);
        if (type == "ack")
            ack = msg;
        else if (type == "reject")
            reject = msg;
        else if (type == "devices")
            devices = msg;
        else if (type == "meters") {
            meters = msg;
            if (msg.hasProperty("loudness")) loudness = msg["loudness"];
        } else if (type == "error")
            err = msg;
        else if (type == "safety")
            safety = msg;
        else if (type == "miniState")
            mini = msg;
    };
    Session session(
        File::getSpecialLocation(File::currentExecutableFile).getParentDirectory().getChildFile("testdata"),
        post, false, false);
    const auto next = [&] {
        for (int i = 0; i < 4; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            session.tick();
        }
    };
    const auto level = [&](const char* key) {
        for (const auto& row : *meters["levels"].getArray())
            if (str(row[0]) == key) return double(row[1]);
        return -1000.;
    };
    session.command(object({{"type", "ready"}}));
    CHECK(devices["devices"].size() >= 5 && devices["live"].isVoid());
    int count = 0;
    int endpoints = 0, formats = 0;
    for (const auto& d : *devices["devices"].getArray()) {
        // Discovery can read Windows properties but must not open streams.
        CHECK(!bool(d["active"]) && d["streamRate"].isVoid() && d["streamChannels"].isVoid());
        const auto id = str(d["id"]);
        if (id.starts_with("capture:") || id.starts_with("render:")) {
            ++endpoints;
            CHECK(d["sampleRate"].isVoid() == d["channels"].isVoid());
            if (!d["sampleRate"].isVoid()) {
                CHECK(int(d["sampleRate"]) > 0 && int(d["channels"]) > 0);
                ++formats;
            }
        } else {
            CHECK(d["sampleRate"].isVoid() && d["channels"].isVoid());
        }
        if (str(d["id"]).starts_with("mic:")) {
            CHECK(d["kind"] == "destination");
            ++count;
        }
    }
    std::cout << formats << "/" << endpoints << " shared endpoint formats available without opening audio\n";
    CHECK(count == 1);

    auto scene = simpleScene();
    put(scene, "loudnessSource", "fx");
    auto sync = [&](int tx) { session.command(object({{"type", "sync"}, {"scene", scene}, {"tx", tx}})); };
    sync(1);
    count = 0;
    for (const auto& d : *devices["devices"].getArray())
        if (str(d["id"]).starts_with("mic:")) ++count;
    CHECK(count == 4); // Legacy unversioned scene.
    CHECK(int(ack["tx"]) == 1 && session.pins() == 1);
    CHECK(double(ack["latency"]["out"]) > 1.4);
    next();
    CHECK(loudness["id"] == "fx" && loudness["scene"] == "test" && bool(loudness["available"]));
    CHECK(loudness["history"].isArray() && double(loudness["truePeak"]) == -120.);
    for (int i = 0; i < 32 && !loudness["history"].size(); ++i) next();
    CHECK(loudness["history"].size() && int(loudness["history"][0]) == -1200);
    session.command(object({{"type", "resetLoudness"}, {"sceneId", "previous"}, {"id", "fx"}}));
    next();
    CHECK(loudness["history"].size() > 0);
    session.command(object({{"type", "resetLoudness"}, {"sceneId", "test"}, {"id", "fx"}}));
    next();
    CHECK(bool(loudness["available"]) && !loudness["history"].size());
    CHECK(level("out") == -120. && level("source") == -120.);
    scene["wires"].getArray()->add(object({{"id", "cycle"}, {"from", "fx"}, {"to", "fx"}, {"tap", "post"}}));
    sync(2);
    CHECK(int(reject["tx"]) == 2 && reject["path"].size() == 2 &&
          reject["error"].toString().contains(Text::fromUTF8("环路")));
    next();
    CHECK(level("out") == -120. && level("source") == -120.);
    scene = simpleScene();
    put(scene["nodes"].getArray()->getReference(1), "mute", true);
    sync(3);
    next();
    CHECK(level("out") == -120. && level("source") == -120.);
    session.command(object({{"type", "test"}, {"id", "out"}}));
    next();
    CHECK(meters["testing"].isVoid() && level("out") == -120.);
    session.command(object({{"type", "panic"}, {"value", true}}));
    next();
    CHECK(level("out") == -120. && meters["testing"].size() == 0);
    CHECK(bool(safety["panic"]) && bool(mini["panic"]));
    session.command(object({{"type", "panic"}}));
    CHECK(session.muted());
    session.command(object({{"type", "panic"}, {"value", false}}));
    CHECK(!session.muted() && !bool(safety["panic"]));
    scene = simpleScene();
    put(scene["nodes"].getArray()->getReference(1), "channels", 1);
    sync(4);
    CHECK(ack["faults"]["fold"].toString().contains(Text::fromUTF8("立体声")));
    next();
    CHECK(level("out") == -120. && level("source") == -120.);
    scene = simpleScene();
    auto& fx = scene["nodes"].getArray()->getReference(1);
    put(fx["slots"].getArray()->getReference(0), "type", "vst:deliberately-absent");
    sync(5);
    CHECK(ack["faults"]["fold"].toString().contains(Text::fromUTF8("缺失")));
    next();
    CHECK(level("out") == -120. && level("source") == -120.);
    CHECK(err["error"].toString().isNotEmpty());
    err = Value{};
    // Removed commands must never inject audio or change device state.
    session.command(object({{"type", "live"}, {"value", false}}));
    session.command(object({{"type", "test"}, {"id", "out"}}));
    next();
    CHECK(err.isVoid() && level("source") == -120. && level("out") == -120.);
    session.command(object({{"type", "hold"}, {"id", "mic:3"}}));
    session.suspend("sleep");
    CHECK(session.muted() && safety["reason"] == "sleep");
    CHECK(bool(mini["panic"]));
    for (const auto& d : *devices["devices"].getArray()) {
        CHECK(!bool(d["active"]));
        if (d["id"] == "play:1" || d["id"] == "mic:3") CHECK(d["state"] != "online");
    }
    session.command(object({{"type", "live"}, {"value", false}}));
    next();
    CHECK(level("out") == -120. && session.muted());
    session.command(object({{"type", "panic"}, {"value", false}}));
    next();
    CHECK(level("out") == -120.);
    CHECK(session.frames() > 24000);
    put(scene, "backend", "banana");
    sync(6);
    count = 0;
    for (const auto& d : *devices["devices"].getArray())
        if (str(d["id"]).starts_with("mic:") || str(d["id"]).starts_with("play:")) ++count;
    CHECK(count == 4);
    put(scene, "backend", "cable");
    put(scene["nodes"].getArray()->getReference(0), "device", "unbound:process:1");
    put(scene["nodes"].getArray()->getReference(2), "device", "obs:1");
    sync(7);
    CHECK(int(ack["tx"]) == 7);
    put(scene["nodes"].getArray()->getReference(0), "device", "obs:2");
    sync(8);
    CHECK(int(reject["tx"]) == 8);
    put(scene, "backend", "bad");
    sync(9);
    CHECK(int(reject["tx"]) == 9);
}
// The WebView sends a temporary scene and consumes replies without retaining
// them. Keeping either the input or miniState alive would mask early deletion.
void runSceneLifetime() {
    struct WatchedScene final : juce::DynamicObject {
        explicit WatchedScene(bool& active)
            : DynamicObject(*simpleScene().getDynamicObject()), inUse(active) {}
        ~WatchedScene() override { CHECK(!inUse); }
        bool& inUse;
    };

    bool inUse = false;
    int acks = 0, previews = 0;
    Session session(
        File::getSpecialLocation(File::currentExecutableFile).getParentDirectory().getChildFile("testdata"),
        [&](const Value& msg) {
            CHECK(msg["type"] != "error" && msg["type"] != "reject");
            if (msg["type"] == "ack") ++acks;
            if (msg["type"] == "miniState") {
                CHECK(msg["scene"]["id"] == "test" && msg["scene"]["nodes"].size() == 3);
                ++previews;
            }
        },
        true);
    auto sync = [&] {
        inUse = false;
        session.command(
            object({{"type", "sync"}, {"scene", Value(new WatchedScene(inUse))}, {"tx", acks + 1}}));
        inUse = true;
    };
    sync();
    for (bool enable : {true, false}) {
        session.command(object({{"type", "live"}, {"value", enable}}));
        CHECK(session.pins() == 1);
        sync();
        session.command(object({{"type", "rebuild"}}));
        CHECK(session.pins() == 1);
        sync();
    }
    CHECK(acks == 7 && previews == 7);
    inUse = false;
}

void runRecovery() {
    Value catalog, ack, error;
    Session session(
        File::getSpecialLocation(File::currentExecutableFile).getParentDirectory().getChildFile("testdata"),
        [&](const Value& m) {
            if (m["type"] == "catalog") catalog = m;
            if (m["type"] == "ack") ack = m;
            if (m["type"] == "error") error = m;
        },
        true);
    session.command(object({{"type", "ready"}}));
    CHECK(bool(catalog["safe"]) && !catalog["list"].size());
    session.command(object({{"type", "scan"}}));
    CHECK(error["error"].toString().contains(Text::fromUTF8("安全模式")));
    auto scene = simpleScene();
    auto& slot = scene["nodes"].getArray()->getReference(1)["slots"].getArray()->getReference(0);
    put(slot, "type", "vst:placeholder");
    slot["buses"].getArray()->add(object({{"index", 1}, {"channels", 2}}));
    scene["wires"].getArray()->add(object(
        {{"id", "ctrl"}, {"from", "source"}, {"to", "fx"}, {"tap", "post"}, {"plugin", "fold"}, {"bus", 1}}));
    session.command(object({{"type", "sync"}, {"scene", scene}, {"tx", 17}}));
    CHECK(int(ack["tx"]) == 17);
    CHECK(ack["faults"]["fold"].toString().contains(Text::fromUTF8("安全模式")));
    CHECK(double(ack["latency"]["out"]) > 1.4);
}
void runStartup() {
    const auto folder = File::getSpecialLocation(File::tempDirectory)
                            .getChildFile("Kotoa startup " + juce::Uuid().toString());
    CHECK(folder.createDirectory().wasOk());
    const auto settings = folder.getChildFile("connections.json");
    auto scene = simpleScene();
    put(scene, "backend", "cable");
    put(scene["nodes"].getArray()->getReference(0), "device", "unbound:input");
    put(scene["nodes"].getArray()->getReference(2), "device", "obs:4");
    auto sync = object({{"type", "sync"}, {"tx", 1}, {"scene", scene}});
    auto deliver = [](const Value& msg) { CHECK(msg["type"] != "reject" && msg["type"] != "error"); };
    {
        Session session(folder, deliver);
        session.command(sync);
        CHECK(session.ready() && !session.muted());
        session.command(object({{"type", "panic"}, {"value", true}}));
        CHECK(session.shutdown());
    }
    const auto saved = juce::JSON::parse(settings);
    CHECK(bool(saved["panic"]) && saved["scene"] == "test");
    CHECK(saved["open"].isArray() && saved["open"].size() == 0);
    {
        Session session(folder, deliver);
        session.command(sync);
        CHECK(session.ready() && session.muted());
        session.command(object({{"type", "panic"}, {"value", false}}));
        CHECK(session.shutdown() && session.muted());
    }
    CHECK(!bool(juce::JSON::parse(settings)["panic"]));
    // A failed state write must be reported to the window on shutdown.
    CHECK(settings.deleteFile() && settings.createDirectory().wasOk());
    CHECK(settings.getChildFile("keep").create().wasOk());
    {
        Session session(folder, [](const Value&) {});
        session.command(sync);
        CHECK(!session.shutdown());
    }
    CHECK(folder.deleteRecursively());
}

void runUpdates() {
    const std::string base = "https://github.com/zyzsdy/kotoa/releases/";
    auto check = [&](std::string tag) { return parseRelease(302, base + "tag/" + tag, "0.3.0"); };
    CHECK(check("v0.10.0").status == "available");
    CHECK(check("v1.0.0").tag == "v1.0.0");
    CHECK(check("0.3.0").status == "current");
    CHECK(check("V0.2.1").status == "current");
    CHECK(check("0.3.0%2Bbuild.1").status == "current");
    CHECK(parseRelease(302, "/zyzsdy/kotoa/releases/tag/v0.3.1", "0.3.0").status == "available");
    for (const auto* tag : {"", "1", "v01.2.3", "v1.2.3-beta", "v2.3.4?ref=x", "1.2.3#x", "1.2.3/", "1.2.3.4",
                            "1.2.3+", "1.2.3+invalid..metadata", "v2.0.0%2Fabc", "v99999999999999999.0.0"})
        CHECK(check(tag).status == "invalid");
    CHECK(parseRelease(302, "https://example.org/zyzsdy/kotoa/releases/tag/v1.0.0", "0.3.0").status ==
          "invalid");
    CHECK(parseRelease(302, base + "tag/v1.0.0", "0.3.0").status == "available");
    CHECK(parseRelease(302, base, "0.3.0").status == "unpublished");
    CHECK(parseRelease(404, "", "0.3.0").status == "unpublished");
    CHECK(parseRelease(500, "", "0.3.0").status == "failed");
}

void runSettings() {
    const auto parent =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Kotoa " + juce::Uuid().toString());
    const auto root = parent.getChildFile("default");
    Profile profile(root);
    CHECK(profile.current == root && !profile.fallback);
    const auto folder = parent.getChildFile(Text::fromUTF8("音声 目录"));
    CHECK(folder.createDirectory().wasOk());
    CHECK(profile.choose(root) == Profile::Choice::same);
    CHECK(profile.choose(parent) == Profile::Choice::invalid);
    const auto unrelated = parent.getChildFile("other application");
    CHECK(unrelated.createDirectory().wasOk());
    CHECK(unrelated.getChildFile("import.json").replaceWithText("{}"));
    CHECK(profile.choose(unrelated) == Profile::Choice::invalid);
    CHECK(profile.choose(folder) == Profile::Choice::migrate);
    const auto vst = parent.getChildFile("vst files");
    const auto child = vst.getChildFile("nested");
    CHECK(child.createDirectory().wasOk());
    CHECK(vst.getChildFile("effect.vst3").create().wasOk());
    CHECK(child.getChildFile("bundle.vst3").createDirectory().wasOk());
    CHECK(child.getChildFile("bundle.vst3/inner.vst3").create().wasOk());
    CHECK(child.getChildFile("ignored.dll").create().wasOk());
    CHECK(Plugins::findModules({vst, child, vst}).size() == 2);
    Value catalog, error;
    auto collect = [&](const Value& m) {
        if (m["type"] == "catalog") catalog = m;
        if (m["type"] == "error") error = m;
    };
    int defaults = 0;
    {
        const auto damaged = parent.getChildFile("invalid preferences");
        CHECK(damaged.createDirectory().wasOk());
        CHECK(damaged.getChildFile("vst-paths.json").replaceWithText(R"({"vst2Enabled":"true"})"));
        Plugins plugins(damaged, collect);
        plugins.catalog();
        CHECK(!error.isVoid() && !plugins.vst2Enabled() && !catalog["folders"].size());
        error = Value{};
    }
    {
        Plugins plugins(root, collect);
        plugins.catalog();
        CHECK(!bool(catalog["scanned"]) && !bool(catalog["vst2Enabled"]) && catalog["folders"].size() == 2);
        plugins.setVst2Enabled(true);
        plugins.catalog();
        CHECK(bool(catalog["vst2Enabled"]));
        defaults = catalog["folders"].size();
        CHECK(defaults >= 5);
        CHECK(catalog["folders"][0].toString().endsWithIgnoreCase("\\VST3"));
        CHECK(catalog["folders"][1].toString().endsWithIgnoreCase("\\Programs\\Common\\VST3"));
        CHECK(catalog["folders"][2].toString().endsWithIgnoreCase("\\Steinberg\\VSTPlugins"));
        CHECK(catalog["folders"][3].toString().endsWithIgnoreCase("\\VSTPlugins"));
        CHECK(catalog["folders"][4].toString().endsWithIgnoreCase("\\VST2"));
        plugins.changeFolders(vst);
        CHECK(catalog["folders"].size() == defaults + 1);
        plugins.changeFolders(vst);
        CHECK(!error.isVoid() && catalog["folders"].size() == defaults + 1);
        plugins.changeFolders({}, 0);
        CHECK(catalog["folders"].size() == defaults &&
              catalog["folders"][defaults - 1].toString() == vst.getFullPathName());
    }
    {
        Plugins plugins(root, collect);
        plugins.catalog();
        CHECK(catalog["folders"][defaults - 1].toString() == vst.getFullPathName());
        plugins.changeFolders({});
        CHECK(catalog["folders"].size() == defaults &&
              catalog["folders"][defaults - 1].toString() != vst.getFullPathName());
    }
    CHECK(root.getChildFile("States").createDirectory().wasOk());
    CHECK(root.getChildFile("States/sample.bin").replaceWithText("parameters"));
    CHECK(root.getChildFile("States/unknown.txt").replaceWithText("ignore"));
    CHECK(root.getChildFile("session.running").replaceWithText("lock"));
    Value data = object({{"kotoa.scenes.v1", "[]"}, {"kotoa.theme", "light"}});
    CHECK(!profile.activate(object({{"kotoa.scenes.v1", "corrupt"}}), Profile::Choice::migrate));
    CHECK(profile.activate(data, Profile::Choice::migrate));
    Profile relocated(root);
    CHECK(relocated.current == folder);
    CHECK(juce::JSON::parse(relocated.importFile())["kotoa.theme"] == "light");
    CHECK(folder.getChildFile("States/sample.bin").loadFileAsString() == "parameters");
    CHECK(!folder.getChildFile("States/unknown.txt").exists());
    CHECK(!folder.getChildFile("session.running").exists());
    CHECK(folder.getChildFile("vst-paths.json").existsAsFile());
    CHECK(Plugins(folder, collect).vst2Enabled());
    CHECK(folder.getChildFile("import.json").replaceWithText("corrupt"));
    Profile recovered(root);
    CHECK(recovered.current == root && recovered.fallback);
    CHECK(recovered.choose(root) == Profile::Choice::existing);
    CHECK(recovered.activate({}, Profile::Choice::existing));
    CHECK(!Profile(root).fallback);
    CHECK(relocated.choose(root) == Profile::Choice::existing);
    CHECK(relocated.activate({}, Profile::Choice::existing));
    CHECK(Profile(root).current == root);
    CHECK(root.getChildFile("States/sample.bin").existsAsFile());
    CHECK(parent.deleteRecursively());
}
} // namespace
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--check-release") {
        const auto result = checkRelease();
        std::cout << result.status << " " << result.tag << "\n";
        return result.status == "failed" || result.status == "invalid" ? 1 : 0;
    }
    juce::ScopedJuceInitialiser_GUI init;
    runUpdates();
    runStartup();
    runSettings();
    runMixerEdits();
    runSceneLifetime();
    runSession();
    runRecovery();
    std::cout << assertions << " desktop assertions passed\n";
}
