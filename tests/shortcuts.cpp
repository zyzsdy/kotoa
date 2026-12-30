// SPDX-License-Identifier: AGPL-3.0-only
#include "Shortcuts.h"
#include <iostream>
#include <windows.h>

using namespace kotoa;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "failed at " << __LINE__ << ": " << #x << "\n";                                     \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (0)
int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI init;
    auto root =
        File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("Kotoa-shortcuts", "", false);
    CHECK(root.createDirectory().wasOk());
    {
        Value scene = juce::JSON::parse(R"({
        "id":"s","backend":"none","nodes":[
            {"id":"mic","kind":"source","channels":2,"rate":48000,"device":"unbound:input","slots":[],"db":0,"mute":true},
            {"id":"music","kind":"mixer","channels":2,"rate":48000,"device":"","slots":[],"db":-5,"mute":false}
        ],"wires":[]})");
        Value config = juce::JSON::parse(R"({"epoch":3,"scene":"s","bindings":[
        {"id":"talk","name":"Talk","mode":"ptt","remote":true,"inputs":["key:Ctrl+65","pad:*:LB&A","pad:2:RT&LX-","osc:/mic"],
          "edits":[{"node":"mic","key":"mute","value":0}]},
        {"id":"music","name":"Music","mode":"hold","inputs":["key:70","key:71"],"edits":[{"node":"music","key":"db","value":-16}]},
        {"id":"duck","mode":"hold","inputs":["key:72"],"edits":[{"node":"music","key":"db","value":-29}]},
        {"id":"third","mode":"hold","inputs":["key:73"],"edits":[{"node":"music","key":"db","value":-35}]},
        {"id":"panic","mode":"press","panic":true,"inputs":["key:120"]},
        {"id":"vol","name":"Level","mode":"absolute","inputs":["pad:1:LT","pad:3:RY","osc:/vol","osc:/xy#2"],"remote":true},
        {"id":"step","mode":"relative","remote":true,"inputs":[]},
        {"id":"once","mode":"press","remote":true,"inputs":["pulse:/hit"]}
    ]})");
        Value mini, last;
        int count = 0;
        auto collect = [&](const Value& m) {
            if (m["type"] == "reject" || m["type"] == "error") std::cerr << json(m) << "\n";
            CHECK(m["type"] != "reject" && m["type"] != "error");
            if (m["type"] == "miniState") mini = m["scene"];
            if (m["type"] == "shortcut" || m["type"] == "shortcutLearned") {
                last = m;
                ++count;
                if (argc > 1) std::cout << json(m) << std::endl;
            }
        };
        Session session(root, collect, true, false);
        Shortcuts keys(session, collect);
        auto sync = [&] { session.command(object({{"type", "sync"}, {"tx", 1}, {"scene", scene.clone()}})); };
        sync();
        auto muted = [&] { return bool(mini["nodes"][0]["mute"]); };
        if (argc == 3) {
            put(config, "network",
                object({{"ws", std::atoi(argv[1])},
                        {"osc", std::atoi(argv[2])},
                        {"oscPeer", "127.0.0.1"},
                        {"token", "0123456789abcdef0123456789abcdef"}}));
            keys.configure(config);
            keys.publish(object({{"epoch", 3}, {"snapshot", object({{"type", "state"}, {"scene", "s"}})}}));
            std::cout << "listening" << std::endl;
            auto end = GetTickCount64() + 15000;
            while (GetTickCount64() < end) {
                keys.tick();
                if (last["id"] == "once" && last["phase"] == "fire" && str(last["source"]).starts_with("ws:"))
                    break;
                Sleep(5);
            }
            CHECK(muted());
        } else {
            keys.configure(config);
            CHECK(muted());
            keys.keyboard(VK_CONTROL, true);
            keys.keyboard('A', true);
            keys.keyboard('A', true);
            keys.keyboard(VK_SHIFT, true);
            keys.keyboard(VK_SHIFT, false);
            CHECK(count == 1 && !muted() && last["phase"] == "down");
            keys.gamepad(0, 0, {}, true);
            keys.gamepad(0, 0x1100, {}, true);
            keys.keyboard(VK_CONTROL, false);
            keys.gamepad(0, 0x3100, {}, true);
            keys.gamepad(0, 0x1100, {}, true);
            CHECK(!muted() && count == 1);
            keys.gamepad(0, 0, {}, false);
            CHECK(muted() && count == 2 && last["phase"] == "cancel");
            keys.keyboard('A', false);
            keys.keyboard(VK_CONTROL, true);
            keys.keyboard('A', true);
            keys.external({"ws:1", "talk", "down", 1, 10}, 10);
            keys.keyboardRemoved();
            CHECK(!muted());
            keys.external({"ws:1", "talk", "up", 0, 20}, 20);
            CHECK(muted());
            keys.keyboard('F', true, true);
            keys.keyboard('F', false);
            CHECK(double(mini["nodes"][1]["db"]) == -5.);
            keys.keyboard('F', true);
            CHECK(double(mini["nodes"][1]["db"]) == -16.);
            keys.keyboard('H', true);
            keys.keyboard('G', true);
            keys.keyboard('I', true);
            keys.keyboard('I', false);
            CHECK(double(mini["nodes"][1]["db"]) == -29.);
            keys.keyboard('H', false);
            keys.keyboard('G', false);
            put(scene["nodes"].getArray()->getReference(1), "db", -7.);
            sync();
            CHECK(double(mini["nodes"][1]["db"]) == -16.);
            keys.keyboard('F', false);
            CHECK(double(mini["nodes"][1]["db"]) == -7.);
            keys.gamepad(0, 0, {}, true);
            keys.gamepad(0, 0, {.73}, true);
            CHECK(last["phase"] == "value" && double(last["value"]) == .73);
            // A held chord at reconnect is ignored. After arming, both the
            // trigger and the stick direction have separate release thresholds.
            keys.gamepad(1, 0, {0, .9, -.9}, true);
            CHECK(muted());
            keys.gamepad(1, 0, {}, true);
            keys.gamepad(1, 0, {0, .65, -.55}, true);
            CHECK(muted());
            keys.gamepad(1, 0, {0, .65, -.65}, true);
            CHECK(!muted());
            keys.gamepad(1, 0, {0, .5, -.5}, true);
            CHECK(!muted());
            keys.gamepad(1, 0, {0, .35, -.5}, true);
            CHECK(muted());
            keys.gamepad(2, 0, {}, true);
            keys.gamepad(2, 0, {0, 0, 0, 0, 0, -.5}, true);
            CHECK(last["phase"] == "value" && double(last["value"]) == .25);
            keys.external({"osc", "/mic", "value", 1, 50}, 50);
            CHECK(!muted());
            keys.expire(2050);
            CHECK(muted());
            keys.external({"ws:1", "Talk", "down", 1, 2100}, 2100);
            keys.external({"ws:2", "talk", "down", 1, 2100}, 2100);
            keys.external({"ws:1", "", "cancel"}, 2200);
            CHECK(!muted());
            keys.external({"ws:2", "", "cancel"}, 2200);
            CHECK(muted());
            keys.learn("key");
            keys.keyboard(120, true);
            CHECK(last["input"] == "key:120" && !session.muted());
            keys.learn("");
            keys.keyboard(120, false);
            keys.keyboard(120, true);
            CHECK(session.muted());
            keys.suspend(true);
            keys.external({"osc", "/mic", "value", 1, 2200}, 2200);
            CHECK(muted());
            keys.suspend(false);
            keys.external({"osc", "/mic", "value", 1, 2500}, 2500);
            CHECK(muted());
            session.command(object({{"type", "panic"}, {"value", false}}));
            keys.external({"osc", "/mic", "value", 1, 2700}, 2700);
            CHECK(!muted());
            put(scene, "id", "another");
            sync();
            CHECK(muted());
            keys.reset();
            CHECK(muted());
        }
    }
    CHECK(root.deleteRecursively());
    std::cout << "ok" << std::endl;
}
