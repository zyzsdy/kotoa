// SPDX-License-Identifier: AGPL-3.0-only
#include "Session.h"
#include "Timing.h"
#include <xmmintrin.h>

namespace kotoa {
namespace {
WasapiPeriods wasapiPeriods(const Value& scene, const Graph& graph) {
    WasapiPeriods periods;
    if (!scene.hasProperty("wasapiExclusive")) return periods;
    const auto* list = scene["wasapiExclusive"].getArray();
    if (!list || list->size() > 256) throw GraphError("WASAPI 独占设置无效");
    for (const auto& item : *list) {
        const auto id = str(item["device"]);
        const auto& ms = item["periodMs"];
        const bool bound = std::any_of(graph.nodes.begin(), graph.nodes.end(), [&](const auto& n) {
            return n.device == id &&
                   ((n.kind == Kind::source && id.starts_with("capture:") && id.size() > 8) ||
                    (n.kind == Kind::destination && id.starts_with("render:") && id.size() > 7));
        });
        if (!item["device"].isString() || !bound || !ms.isInt() || !validExclusivePeriod(int(ms)) ||
            !periods.emplace(id, int(ms)).second)
            throw GraphError("WASAPI 独占设置无效");
    }
    return periods;
}
const juce::Array<Value>& items(const Value& value, int max) {
    const auto* a = value.getArray();
    if (!a || a->size() > max) throw GraphError("场景数据无效或过大");
    return *a;
}
bool numeric(const Value& value) {
    return value.isInt() || value.isInt64() || value.isDouble();
}
void readControls(const Value& node, Node& n) {
    if (node.hasProperty("solo")) {
        if (!node["solo"].isBool() || (n.kind != Kind::mixer && bool(node["solo"])))
            throw GraphError("独奏设置无效", {n.id});
        n.solo = bool(node["solo"]);
    }
    // Scenes predating the mixer controls omit the whole group.
    if (node.hasProperty("pan") || node.hasProperty("width") || node.hasProperty("swap") ||
        node.hasProperty("invert") || node.hasProperty("bypass")) {
        if (!numeric(node["pan"]) || !numeric(node["width"]) || !node["swap"].isBool() ||
            !node["invert"].isBool() || !node["bypass"].isBool() || std::abs(double(node["pan"])) > 100 ||
            std::abs(double(node["width"])) > 100)
            throw GraphError("混音器声相或直通参数无效", {n.id});
        n.pan = float(node["pan"]);
        n.width = float(node["width"]);
        n.swap = bool(node["swap"]);
        n.invert = bool(node["invert"]);
        n.bypass = bool(node["bypass"]);
    }
    if (node.hasProperty("channelMode")) {
        const auto& mode = node["channelMode"];
        if (!mode.isString()) throw GraphError("设备声道模式无效", {n.id});
        if (mode == "auto") return;
        if (!n.device.starts_with("capture:") && !n.device.starts_with("render:") &&
            !n.device.starts_with("asio:") && n.device != "unbound:input" && n.device != "unbound:output")
            throw GraphError("设备声道模式无效", {n.id});
        if (mode == "sum")
            n.channelMode = ChannelMode::sum;
        else if (mode == "left")
            n.channelMode = ChannelMode::left;
        else if (mode == "right")
            n.channelMode = ChannelMode::right;
        else
            throw GraphError("设备声道模式无效", {n.id});
    }
}
void readParams(const Value& data, Slot& slot, const Id& owner) {
    const auto rules = paramRules(slot.type);
    const auto* values = data.getDynamicObject();
    if (rules.empty() || !values || values->getProperties().size() != int(rules.size()))
        throw GraphError("内置插件参数无效", {owner});
    for (const auto& rule : rules) {
        const auto& value = data[rule.name];
        if (!numeric(value) || !(float(value) >= rule.min && float(value) <= rule.max) ||
            (slot.type == "mono" && std::trunc(double(value)) != double(value)))
            throw GraphError("内置插件参数无效", {owner});
        slot.params.*rule.field = float(value);
    }
}
} // namespace
Graph parseScene(const Value& scene) {
    Graph graph;
    if (!scene["id"].isString() || scene["id"].toString().isEmpty()) throw GraphError("无效场景");
    for (const auto& node : items(scene["nodes"], 256)) {
        Node n;
        n.id = str(node["id"]);
        if (node["kind"] == "source")
            n.kind = Kind::source;
        else if (node["kind"] == "mixer")
            n.kind = Kind::mixer;
        else if (node["kind"] == "destination")
            n.kind = Kind::destination;
        else
            throw GraphError("未知节点类型");
        n.device = str(node["device"]);
        n.rate = int(node["rate"]);
        n.channels = int(node["channels"]);
        if (!numeric(node["db"]) || !node["mute"].isBool()) throw GraphError("增益或静音参数无效");
        n.db = float(node["db"]);
        n.mute = bool(node["mute"]);
        readControls(node, n);
        for (const auto& fx : items(node["slots"], 64)) {
            if (!fx["bypass"].isBool()) throw GraphError("插件或辅助总线无效", {n.id});
            Slot slot{str(fx["id"]), str(fx["type"]), bool(fx["bypass"])};
            slot.vst2 = slot.type.starts_with("vst:") && fx["format"] == "VST2";
            if (fx.hasProperty("params")) readParams(fx["params"], slot, n.id);
            for (const auto& b : items(fx["buses"], 16))
                slot.buses.push_back({int(b["index"]), int(b["channels"])});
            if (slot.type == "duck") {
                if (slot.buses != std::vector<Bus>{{1, 2}}) throw GraphError("内置压缩器需要立体声辅助输入");
            } else if (!slot.type.starts_with("vst:") && !slot.buses.empty())
                throw GraphError("不支持此侧链总线");
            n.slots.push_back(std::move(slot));
        }
        graph.nodes.push_back(std::move(n));
    }
    if (scene.hasProperty("loudnessSource")) {
        graph.loudnessSource = str(scene["loudnessSource"]);
        if (!scene["loudnessSource"].isString() ||
            (!graph.loudnessSource.empty() &&
             std::none_of(graph.nodes.begin(), graph.nodes.end(), [&](const auto& node) {
                 return node.id == graph.loudnessSource && node.kind != Kind::source;
             })))
            throw GraphError("响度监视来源无效");
    }
    if (scene.hasProperty("miniMixers")) {
        std::set<Id> mixers;
        for (const auto& n : graph.nodes)
            if (n.kind == Kind::mixer) mixers.insert(n.id);
        for (const auto& id : items(scene["miniMixers"], 256))
            if (!id.isString() || !mixers.erase(str(id))) throw GraphError("悬浮条通道设置无效");
    }
    for (const auto& wire : items(scene["wires"], maxWires)) {
        Wire w{str(wire["id"]),  str(wire["from"]),   str(wire["to"]),
               str(wire["tap"]), str(wire["plugin"]), int(wire["bus"])};
        if (wire.hasProperty("sendLevel")) {
            const auto& level = wire["sendLevel"];
            if (!numeric(level) || !(double(level) >= 0 && double(level) <= 1))
                throw GraphError("发送量超出范围", {w.from, w.to});
            w.sendLevel = float(level);
        }
        graph.wires.push_back(std::move(w));
    }
    return graph;
}

Session::Session(File root, Send send, bool safeMode, bool connect, DeviceAccess io)
    : post(std::move(send)), connectionFile(root.getChildFile("connections.json")),
      autoConnect(connect && !safeMode), plugins(root, post, safeMode),
      devices(engine.panic, std::move(io), &clock), audio([this](std::stop_token stop) { process(stop); }) {}
Value Session::connectionState(bool panic) const {
    if (!autoConnect || !plan) return {};
    auto state = devices.startupState();
    put(state, "scene", Text(sceneId));
    put(state, "panic", panic);
    return state;
}
bool Session::saveState(const Value& connections) {
    bool saved = connections.isVoid() || connectionFile.replaceWithText(json(connections));
    // The live processor may be shared by every scene. Never save its
    // current values over a dormant scene's snapshot.
    if (!plugins.save(plan.get(), sceneId)) saved = false;
    for (const auto& [id, rack] : scenes)
        if (id != sceneId && !Racks::save(rack)) saved = false;
    return saved;
}
bool Session::flush() {
    return saveState(connectionState(muted()));
}
bool Session::shutdown() {
    if (!audio.joinable()) return true;
    // Stop all sound immediately. Save the user's mute state and open ports
    // as they were before shutdown, even when a plug-in takes time to save.
    const bool panic = engine.panic.exchange(true);
    audio.request_stop();
    audio.join();
    const auto connections = connectionState(panic);
    devices.stopAll();
    const bool saved = saveState(connections);
    plugins.closeAll();
    return saved;
}
Session::~Session() {
    shutdown();
}

void Session::process(std::stop_token stop) {
    _mm_setcsr(_mm_getcsr() | 0x8040);
    AudioPriority priority;
    PeriodicClock timer;
    if (!timer.start()) {
        clockFailed = true;
        return;
    }
    static_assert(RenderClock::normalFrames == transport::quantum);
    unsigned frames = RenderClock::normalFrames;
    while (!stop.stop_requested()) {
        if (!timer.wait()) {
            clockFailed = true;
            return;
        }
        clock.tick(int(frames));
        const auto next = clock.timerFrames();
        if (frames != next) {
            frames = next;
            timer.changePeriod(std::chrono::microseconds(1000000LL * frames / clockRate));
        }
    }
}

Racks::Rack Session::prepare(const Id& id, const Graph& graph, bool force) {
    static const Racks::Rack empty;
    const auto previous = scenes.find(id);
    return racks.prepare(id, graph, previous == scenes.end() ? empty : previous->second, force);
}

std::shared_ptr<Plan> Session::buildPlan(const Graph& graph, const Racks::Rack& rack) {
    return std::make_shared<Plan>(
        graph, [&](const Id& key, Kind kind) { return devices.bind(key, kind); },
        [&](Slot& slot, int, int) { return Racks::bind(rack, slot); });
}

void Session::setVst2Enabled(bool enabled) {
    const bool previous = plugins.vst2Enabled();
    if (enabled == previous) return plugins.catalog();
    if (plugins.scanning()) throw GraphError("请等待插件扫描结束");
    if (!enabled && plan) {
        const auto active = Racks::vst2Bindings(scenes.at(sceneId));
        if (!active.empty()) {
            for (const auto& [key, _] : active) plugins.closeEditor(key);
            Engine::Edit edit(engine);
            Racks::capture(active);
        }
        for (const auto& [_, rack] : scenes)
            if (!Racks::save(Racks::vst2Bindings(rack)))
                throw GraphError("部分插件状态无法保存，请检查用户目录");
    }
    plugins.setVst2Enabled(enabled);
    bool updated = false;
    try {
        auto next = scenes;
        for (auto& [id, rack] : next)
            if (id != sceneId) racks.refreshVst2(id, rack);
        // Prepare the live scene last so shared VST2 instances have its
        // settings. Existing VST3, stock effects and ports stay in service.
        if (plan && racks.refreshVst2(sceneId, next.at(sceneId))) {
            auto replacement = buildPlan(parseScene(last), next.at(sceneId));
            Engine::Edit edit(engine);
            edit.replace(replacement);
            plan = std::move(replacement);
            updated = true;
        }
        scenes.swap(next);
    } catch (...) {
        plugins.setVst2Enabled(previous);
        throw;
    }
    plugins.catalog();
    if (updated) snapshot(0);
}

namespace {
// Momentary controls must never leak into a saved scene, plug-in preset or undo
// entry. Recompose them over the latest accepted edit, including in the mini bar.
Value effectiveScene(const Value& base, const Value& edits) {
    if (!edits.isArray() || !edits.size()) return base;
    auto result = base.clone();
    for (const auto& edit : items(edits, 2048)) {
        auto find = [](const Value& list, const Value& id) -> Value {
            for (auto& item : items(list, 256))
                if (item["id"] == id) return item;
            throw GraphError("快捷键目标已失效");
        };
        auto n = find(result["nodes"], edit["node"]);
        const auto key = str(edit["key"]);
        const auto& value = edit["value"];
        if (!numeric(value) || !std::isfinite(double(value))) throw GraphError("快捷键参数无效");
        if (key == "mute" || key == "solo" || key == "invert" || key == "swap" || key == "bypass") {
            put(n, key.c_str(), double(value) != 0.);
        } else if (key == "db" || key == "width" || key == "pan") {
            put(n, key.c_str(), value);
        } else if (key == "slot" || key == "param") {
            auto slot = find(n["slots"], edit["slot"]);
            if (slot["type"] != edit["plugin"]) throw GraphError("快捷键目标已失效");
            if (key == "slot") {
                put(slot, "bypass", double(value) != 0.);
            } else {
                auto params = slot["params"];
                auto arg = edit["arg"].toString();
                if (arg.isEmpty() || !params.hasProperty(arg)) throw GraphError("快捷键目标已失效");
                put(params, arg, value);
            }
        } else
            throw GraphError("快捷键参数无效");
    }
    return result;
}
} // namespace
bool Session::setHeld(const Id& scene, const Value& edits) {
    if (!plan || scene != sceneId) return false;
    try {
        const auto graph = parseScene(effectiveScene(last, edits));
        plan->setControls(graph);
        held = edits;
        miniState(horizontal);
        return true;
    } catch (const GraphError& e) {
        held = Value();
        plan->setControls(parseScene(last));
        error(post, Text::fromUTF8(e.what()));
        miniState(horizontal);
        return false;
    }
}
void Session::sync(const Value& scene, bool force, int tx, const Id& copyFrom) {
    auto graph = parseScene(scene);
    const auto exclusive = wasapiPeriods(scene, graph);
    const auto& buffer = scene["asioBuffer"];
    if (scene.hasProperty("asioBuffer") && (!buffer.isInt() || int(buffer) < 0 || int(buffer) > 2048))
        throw GraphError("ASIO 缓冲范围无效");
    const auto& rate = scene["asioRate"];
    if (scene.hasProperty("asioRate") &&
        (!rate.isInt() || (int(rate) && std::find(std::begin(asioRates), std::end(asioRates), int(rate)) ==
                                            std::end(asioRates))))
        throw GraphError("ASIO 采样率无效");
    const bool hasAsioSwitch = scene.hasProperty("asioEnabled");
    if (hasAsioSwitch && !scene["asioEnabled"].isBool()) throw GraphError("ASIO 开关无效");
    const AsioConfig config{int(buffer), int(rate), !hasAsioSwitch || bool(scene["asioEnabled"])};
    auto mode = Backend::native; // 0.1 scenes referenced the unsigned driver directly.
    if (scene["backend"] == "none")
        mode = Backend::none;
    else if (scene["backend"] == "cable")
        mode = Backend::cable;
    else if (scene["backend"] == "banana")
        mode = Backend::banana;
    else if (!scene["backend"].isVoid() && scene["backend"] != "native")
        throw GraphError("未知的虚拟音频后端");
    const auto id = str(scene["id"]);
    // Copy and activate in the same transaction. A failed state write must
    // not replace the current mix with default VST settings.
    if (!copyFrom.empty() &&
        (copyFrom != sceneId || !plan || scenes.contains(id) || !plan->structurallyEqual(graph) ||
         !plugins.save(plan.get(), sceneId) || !plugins.copyStates(sceneId, id, graph)))
        throw GraphError("无法复制插件状态，已保留原场景");
    const bool starting = !plan;
    const bool switching = sceneId != id;
    const bool sameGraph = plan && plan->structurallyEqual(graph);
    const bool retainHeld = !switching && sameGraph && held.size() > 0;
    if (retainHeld) graph = parseScene(effectiveScene(scene, held));
    if (!force && !switching && sameGraph && mode == devices.backend && config == devices.asioConfig) {
        plan->setControls(graph);
        // Changing only a stopped endpoint's mode must leave active racks,
        // PDC history and independent live outputs (including OBS) alone.
        if (devices.configureWasapi(exclusive)) post(devices.status());
    } else {
        if (!starting && !switching && (force || !sameGraph) && !plugins.save(plan.get(), id))
            error(post, Text::fromUTF8("部分插件状态无法保存，请检查用户目录"));
        auto rack = prepare(id, graph, force);
        auto next = !force && sameGraph && Racks::matches(rack, *plan) ? plan : buildPlan(graph, rack);
        plugins.closeAll();
        {
            Engine::Edit edit(engine);
            if (plan) Racks::capture(scenes.at(sceneId));
            try {
                Racks::recall(rack);
                // Some presets change latency. Recompute compensation using
                // the already running effects, never re-prepare the plug-ins.
                if (!Racks::matches(rack, *next)) next = buildPlan(graph, rack);
                next->setControls(graph, true);
            } catch (...) {
                if (plan) {
                    try {
                        Racks::recall(scenes.at(sceneId));
                    } catch (...) {
                        suspend(Text::fromUTF8("无法还原插件状态，已安全静音"));
                        throw GraphError("无法还原插件状态，已安全静音");
                    }
                }
                throw;
            }
            if (!autoConnect && switching && devices.live) devices.stopAll();
            devices.activate(graph, mode, autoConnect ? id : Id{}, config, exclusive);
            if (starting && autoConnect && connectionFile.existsAsFile()) {
                const auto previous = juce::JSON::parse(connectionFile);
                if (bool(previous["panic"])) {
                    engine.panic = true;
                    post(object({{"type", "safety"}, {"panic", true}}));
                }
                if (!previous["scene"].isString() || !previous["panic"].isBool() ||
                    (str(previous["scene"]) == id && !devices.restore(previous)))
                    error(post, Text::fromUTF8("设备连接记录损坏，请逐路确认"));
            }
            next->attachPorts();
            edit.replace(next);
        }
        plan = std::move(next);
        scenes.insert_or_assign(id, std::move(rack));
        sceneId = id;
        if (!switching && (!sameGraph || force)) Racks::trim(scenes, sceneId);
        failedPlugins.clear();
        post(devices.status());
    }
    // Rebuild passes last itself. juce::var releases its old object
    // before copying, so self-assignment could destroy the only scene reference.
    const bool cancelled = !retainHeld && held.size() > 0;
    if (!retainHeld) held = Value();
    if (&scene != &last) last = scene;
    if (cancelled) post(object({{"type", "releaseShortcuts"}}));
    snapshot(tx);
    miniState(horizontal);
}

void Session::snapshot(int tx) {
    auto faults = object(), latency = object(), samples = object(), wireDelay = object(),
         alignMain = object();
    latencyChanged = false;
    for (const auto& w : plan->config().wires) {
        const int delay = plan->wireDelay(w.id);
        if (delay) put(wireDelay, Text(w.id), delay);
    }
    for (const auto& n : plan->config().nodes) {
        put(latency, Text(n.id), plan->latency(n.id));
        for (const auto& s : n.slots) {
            const auto& slot = plan->plugin(s.id);
            auto* fx = slot.effect.get();
            if (fx) {
                put(samples, Text(s.id), slot.alignDry.frames());
                if (fx->latency() != slot.alignDry.frames()) latencyChanged = true;
            }
            if (slot.alignMain.frames()) put(alignMain, Text(s.id), slot.alignMain.frames());
            if (!s.error.empty()) put(faults, Text(s.id), Text(s.error));
            if (auto* vst = dynamic_cast<Vst*>(fx); vst && vst->failed()) {
                failedPlugins.insert(s.id);
                put(faults, Text(s.id), Text::fromUTF8("插件处理异常"));
            }
        }
    }
    post(object({{"type", "ack"},
                 {"tx", tx},
                 {"faults", faults},
                 {"latency", latency},
                 {"samples", samples},
                 {"wireDelay", wireDelay},
                 {"alignMain", alignMain},
                 {"latencyChanged", latencyChanged}}));
}
void Session::fail(int tx, const Text& why, const std::vector<Id>& ids) {
    if (!tx) {
        error(post, why);
        return;
    }
    auto path = array();
    for (const auto& id : ids) path.append(Text(id));
    post(object({{"type", "reject"}, {"tx", tx}, {"error", why}, {"path", path}}));
}
void Session::suspend(const Text& reason) {
    engine.panic = true;
    devices.holdAll();
    post(object({{"type", "safety"}, {"panic", true}, {"reason", reason}}));
    post(devices.status());
    miniState(horizontal);
}

void Session::command(const Value& msg) {
    const auto action = msg["type"].toString();
    const auto id = str(msg["id"]);
    const int tx = int(msg["tx"]);
    try {
        if (action == "ready" || action == "refresh") {
            devices.refresh();
            lastDevices = juce::Time::getMillisecondCounterHiRes();
        }
        if (action == "ready") {
            subscribed = true;
            post(devices.status());
            post(object({{"type", "safety"}, {"panic", muted()}}));
            plugins.catalog();
        } else if (action == "refresh") {
            post(devices.status());
        } else if (action == "inspectAsio" || action == "asioPanel") {
            devices.inspectAsio(id, action == "asioPanel");
            post(devices.status());
        } else if (action == "prepareScene") {
            const auto& scene = msg["scene"];
            const auto key = str(scene["id"]);
            if (key != sceneId) {
                auto rack = prepare(key, parseScene(scene), false);
                // Decode stored presets before audio starts. A late prepare
                // must never change settings under an active editor or graph.
                if (!plan) Racks::recall(rack);
                scenes.insert_or_assign(key, std::move(rack));
            }
        } else if (action == "sync") {
            sync(msg["scene"], false, tx, str(msg["copyFrom"]));
        } else if (action == "panic") {
            if (!msg["value"].isBool()) throw GraphError("静音指令无效");
            engine.panic = clockStopped || bool(msg["value"]);
            post(object({{"type", "safety"}, {"panic", muted()}}));
            miniState(horizontal);
            if (clockStopped) throw GraphError("音频时钟已停止，请重启应用");
        } else if (action == "resetFolders") {
            plugins.changeFolders({});
        } else if (action == "removeFolder" && msg["index"].isInt() && int(msg["index"]) >= 0) {
            plugins.changeFolders({}, int(msg["index"]));
        } else if (action == "setVst2Enabled") {
            if (!msg["value"].isBool()) throw GraphError("无效的 VST2 插件设置");
            setVst2Enabled(bool(msg["value"]));
        } else if (action == "scan") {
            plugins.scan();
        } else if (action == "rebuild" && plan) {
            sync(last, true, 0);
        } else if (action == "resume" || action == "resumeAsio") {
            if (clockStopped) throw GraphError("音频时钟已停止，请重启应用");
            if (action == "resumeAsio") {
                const auto& list = items(msg["ids"], 256);
                if (list.isEmpty() || str(msg["sceneId"]) != sceneId) throw GraphError("设备尚未绑定");
                std::vector<Id> group;
                for (const auto& device : list) {
                    if (!device.isString()) throw GraphError("ASIO 驱动标识无效");
                    group.push_back(str(device));
                }
                devices.resumeAsio(group);
            } else {
                const int ms = devices.exclusivePeriod(id);
                if ((ms >= 0 || msg.hasProperty("exclusiveMs")) &&
                    (ms < 0 || str(msg["sceneId"]) != sceneId || !msg["exclusiveMs"].isInt() ||
                     int(msg["exclusiveMs"]) != ms))
                    throw GraphError("WASAPI 设置已改变，请重新确认连接");
                devices.resume(id);
            }
            if (plan) plan->attachPorts();
            post(devices.status());
        } else if (action == "hold") {
            devices.hold(id);
            post(devices.status());
        } else if (action == "holdAsio") {
            devices.holdAsio();
            post(devices.status());
        } else if (action == "editor" && plan) {
            plugins.open(id, *plan);
        } else if (action == "deleteStates" && plan) {
            const auto removed = str(msg["scene"]["id"]);
            if (!removed.empty() && removed != sceneId) {
                const auto graph = parseScene(msg["scene"]);
                scenes.erase(removed);
                Racks::trim(scenes, sceneId);
                devices.forget(removed);
                plugins.deleteStates(removed, graph);
            }
        } else if (action == "resetLoudness" && plan && str(msg["sceneId"]) == sceneId &&
                   id == str(last["loudnessSource"])) {
            plan->resetLoudness();
            lastLoudness = 0;
        } else if (action == "clearClip" && plan) {
            for (const auto& n : plan->config().nodes)
                if (id.empty() || n.id == id) plan->params(n.id).meter.clip = false;
        }
    } catch (const GraphError& e) {
        fail(tx, Text::fromUTF8(e.what()), e.path);
    } catch (const std::exception&) {
        fail(tx, Text::fromUTF8("宿主无法处理该操作，原配置已保留"), {});
    }
}

int Session::pins() const {
    if (last["miniMixers"].isArray()) return last["miniMixers"].size();
    int count = 0;
    if (const auto* list = last["nodes"].getArray())
        for (const auto& n : *list)
            if (bool(n["pinned"]) && n["kind"] == "mixer") ++count;
    return count;
}
void Session::miniState(bool row) {
    horizontal = row;
    if (!last.isVoid())
        post(object({{"type", "miniState"},
                     {"scene", effectiveScene(last, held)},
                     {"panic", engine.panic.load()},
                     {"horizontal", row}}));
}
void Session::meters() {
    Value levels = array();
    if (plan)
        for (const auto& n : plan->config().nodes) {
            auto& m = plan->params(n.id).meter;
            auto values = array();
            values.append(Text(n.id));
            for (auto& peak : m.peak) values.append(decibels(peak.exchange(0.f)));
            values.append(m.clip.load());
            values.append(m.reduction.load());
            for (auto& rms : m.rms) values.append(decibels(rms.load()));
            if (n.device.starts_with("capture:") || n.device.starts_with("asio:in:"))
                for (auto& peak : m.inputPeak) values.append(decibels(peak.exchange(0.f)));
            levels.append(values);
        }
    auto message =
        object({{"type", "meters"},
                {"levels", levels},
                {"timerFrames", clockStopped || clock.externalFrames ? 0 : int(clock.renderFrames.load())},
                {"cpu", clock.cpu.load()},
                {"late", int(clock.late.load())},
                {"drops", int(clock.late.load() + devices.errors())}});
    // Ship one complete, bounded history to both WebViews. Opening the bar or
    // returning from the canvas never starts a second measurement timeline.
    if (plan && monitoring() && lastTelemetry - lastLoudness >= 99.) {
        lastLoudness = lastTelemetry;
        const auto* frame = plan->loudness();
        auto data = object({{"scene", Text(sceneId)},
                            {"id", last["loudnessSource"]},
                            {"available", !clockStopped && frame && frame->available}});
        if (!clockStopped && frame && frame->available) {
            put(data, "intervals", juce::int64(frame->intervals));
            put(data, "momentary", frame->momentary);
            put(data, "shortTerm", frame->shortTerm);
            put(data, "truePeak", frame->truePeak);
            put(data, "maximum", frame->maximum);
            auto history = array();
            history.getArray()->ensureStorageAllocated(frame->size);
            for (int i = frame->size; i > 0; --i) {
                const auto index = (frame->head + LoudnessFrame::capacity - i) % LoudnessFrame::capacity;
                history.append(int(std::round(frame->history[index] * 10)));
            }
            put(data, "history", history);
        }
        put(message, "loudness", data);
    }
    post(message);
}
void Session::tick() {
    engine.collect();
    if (!subscribed) return;
    if (devices.pollAsio()) post(devices.status());
    if (clockFailed.exchange(false)) {
        clockStopped = true;
        suspend(Text::fromUTF8("音频时钟已停止，请重启应用"));
    }
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (now - lastTelemetry >= 1000. / 30) {
        if (now - lastTelemetry > 100)
            lastTelemetry = now;
        else
            lastTelemetry += 1000. / 30;
        meters();
        plugins.poll(plan.get(), sceneId);
    }
    if (now - lastDevices > 1500) {
        lastDevices = now;
        devices.refresh();
        post(devices.status());
        bool changed = false, needsUpdate = false;
        if (plan)
            for (const auto& n : plan->config().nodes)
                for (const auto& slot : n.slots) {
                    const auto& effect = plan->plugin(slot.id);
                    auto* vst = dynamic_cast<Vst*>(effect.effect.get());
                    if (vst && vst->failed() && !failedPlugins.contains(slot.id)) changed = true;
                    if (vst && vst->latency() != effect.alignDry.frames()) needsUpdate = true;
                }
        if (changed || latencyChanged != needsUpdate) snapshot(0);
    }
}
} // namespace kotoa
