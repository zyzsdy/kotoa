// SPDX-License-Identifier: AGPL-3.0-only
#include "Shortcuts.h"
#include <windows.h>
#include <Xinput.h>
#include <bit>

namespace kotoa {
namespace {
constexpr std::array<const char*, 6> axisNames{"LT", "RT", "LX", "LY", "RX", "RY"};
constexpr std::array<const char*, 26> buttonNames{
    "Up", "Down", "Left", "Right", "Start", "Back", "LS",  "RS",  "LB",  "RB",  "",    "",    "A",
    "B",  "X",    "Y",    "LT",    "RT",    "LX-",  "LX+", "LY-", "LY+", "RX-", "RX+", "RY-", "RY+"};
Id chord(unsigned mask) {
    Id result;
    for (unsigned bit = 0; bit < buttonNames.size(); ++bit)
        if ((mask & (1u << bit)) && *buttonNames[bit]) {
            if (!result.empty()) result += "&";
            result += buttonNames[bit];
        }
    return result;
}
unsigned buttonMask(std::string_view input) {
    unsigned mask = 0;
    for (;;) {
        auto end = input.find('&');
        auto item = std::ranges::find(buttonNames, input.substr(0, end));
        if (item == buttonNames.end() || !**item) return 0;
        mask |= 1u << (item - buttonNames.begin());
        if (end == input.npos) return mask;
        input.remove_prefix(end + 1);
    }
}
double stick(short sample) {
    const double n = sample / (sample < 0 ? 32768. : 32767.);
    return std::copysign(std::max(0., (std::abs(n) - .2) / .8), n);
}
bool modifier(unsigned code) {
    return code == VK_CONTROL || code == VK_MENU || code == VK_SHIFT || code == VK_LWIN || code == VK_RWIN;
}
bool momentary(const Id& mode) {
    return mode == "hold" || mode == "ptt";
}
bool continuous(const Id& mode) {
    return mode == "absolute" || mode == "relative";
}
} // namespace

Shortcuts::Shortcuts(Session& s, Send deliver, void* hwnd)
    : session(s), post(std::move(deliver)), window(hwnd) {}
Shortcuts::~Shortcuts() {
    if (registered) {
        RAWINPUTDEVICE device{1, 6, RIDEV_REMOVE, nullptr};
        RegisterRawInputDevices(&device, 1, sizeof device);
    }
}
void Shortcuts::registration() {
    bool need = !paused && (wantKeyboard || learning == "key");
    if (!window || registered == need) return;
    RAWINPUTDEVICE device{1, 6, DWORD(need ? RIDEV_INPUTSINK | RIDEV_DEVNOTIFY : RIDEV_REMOVE),
                          need ? static_cast<HWND>(window) : nullptr};
    if (!RegisterRawInputDevices(&device, 1, sizeof device)) {
        error(post, Text::fromUTF8("无法注册后台键盘输入"));
        return;
    }
    registered = need;
    keys.fill(false);
}
void Shortcuts::configure(const Value& msg) {
    reset();
    learning.clear();
    epoch = int(msg["epoch"]);
    scene = str(msg["scene"]);
    bindings.clear();
    wantKeyboard = wantPad = false;
    if (auto* list = msg["bindings"].getArray())
        for (const auto& item : *list) {
            Binding b{str(item["id"]), str(item["name"]), str(item["mode"])};
            if (b.id.empty() || lookup(b.id)) continue;
            if (auto* inputs = item["inputs"].getArray())
                for (auto& input : *inputs) {
                    const auto key = str(input);
                    wantKeyboard |= key.starts_with("key:");
                    wantPad |= key.starts_with("pad:");
                    b.inputs.push_back(key);
                }
            b.remote = bool(item["remote"]);
            b.panic = bool(item["panic"]);
            b.edits = item["edits"];
            bindings.push_back(std::move(b));
        }
    registration();
    const auto& net = msg["network"];
    remote.drain();
    remote.configure({int(net["ws"]), int(net["osc"]), window && bool(net["wsLan"]),
                      window ? str(net["oscPeer"]) : "127.0.0.1", str(net["token"])});
    notifyState();
}
void Shortcuts::learn(const Text& device) {
    reset();
    learning = device.toStdString();
    registration();
}
void Shortcuts::learned(const Id& input) {
    post(object({{"type", "shortcutLearned"}, {"input", Text(input)}}));
}
void Shortcuts::notifyState() {
    status = remote.status();
    auto online = array();
    for (int i = 0; i < 4; ++i)
        if (pads[i].online) online.append(i + 1);
    post(object({{"type", "shortcutStatus"},
                 {"pads", online},
                 {"ws", status.ws},
                 {"osc", status.osc},
                 {"clients", status.clients},
                 {"dropped", status.dropped},
                 {"keyboard", registered}}));
}
void Shortcuts::publish(const Value& state) {
    if (int(state["epoch"]) == epoch && state["snapshot"].isObject())
        remote.publish(json(state["snapshot"]).toStdString());
}
const Shortcuts::Binding* Shortcuts::lookup(const Id& id) const {
    for (const auto& b : bindings)
        if (b.id == id) return &b;
    return nullptr;
}
void Shortcuts::dispatch(const Binding& b, const Id& source, const Id& phase, double value) {
    if (b.panic && (phase == "down" || phase == "fire"))
        session.command(object({{"type", "panic"}, {"value", true}}));
    post(object({{"type", "shortcut"},
                 {"id", Text(b.id)},
                 {"phase", Text(phase)},
                 {"epoch", epoch},
                 {"source", Text(source)},
                 {"value", value}}));
}
bool Shortcuts::applyHeld() {
    auto edits = array();
    // A second trigger for the same binding extends its lifetime without
    // changing its priority relative to another held override.
    for (const auto& id : layers)
        if (auto* b = lookup(id))
            if (auto* list = b->edits.getArray())
                for (auto& edit : *list) edits.append(edit);
    if (session.setHeld(scene, edits)) return true;
    // Session has already discarded invalid overrides. Clear every owner
    // and the displayed state as well, without synthesizing release actions.
    std::erase_if(held, [&](auto& press) { return std::ranges::find(layers, press.id) != layers.end(); });
    for (const auto& id : layers)
        if (auto* b = lookup(id)) dispatch(*b, "", "cancel");
    layers.clear();
    return false;
}
void Shortcuts::down(const Binding& b, const Id& source, std::uint64_t until) {
    if (paused || !learning.empty() || scene != session.currentScene() ||
        (session.muted() && momentary(b.mode)))
        return;
    for (auto& p : held)
        if (p.source == source) {
            p.deadline = until;
            return;
        }
    if (held.size() >= 512) {
        reset();
        error(post, Text::fromUTF8("按住的快捷键过多，已全部释放"));
        return;
    }
    bool first = std::ranges::none_of(held, [&](auto& p) { return p.id == b.id; });
    held.push_back({source, b.id, until});
    if (momentary(b.mode)) {
        if (!first) return;
        layers.push_back(b.id);
        if (!applyHeld()) return;
    }
    dispatch(b, source, "down");
}
void Shortcuts::release(const Id& source, bool cancel) {
    auto p = std::ranges::find(held, source, &Press::source);
    if (p == held.end()) return;
    const auto* b = lookup(p->id);
    const auto key = p->source;
    held.erase(p);
    if (!b) return;
    if (momentary(b->mode)) {
        if (std::ranges::any_of(held, [&](auto& other) { return other.id == b->id; })) return;
        std::erase(layers, b->id);
        applyHeld();
    }
    dispatch(*b, key, cancel ? "cancel" : "up");
}
void Shortcuts::cancelPrefix(const Id& prefix) {
    std::vector<Id> keys;
    for (const auto& p : held)
        if (p.source.starts_with(prefix)) keys.push_back(p.source);
    for (auto& key : keys) release(key, true);
}
void Shortcuts::reset() {
    // Cancel all layers together to avoid briefly uncovering an older hold.
    auto previous = std::exchange(held, {});
    if (!layers.empty()) {
        layers.clear();
        session.setHeld(scene, array());
    }
    for (const auto& press : previous)
        if (auto* b = lookup(press.id)) dispatch(*b, press.source, "cancel");
}
void Shortcuts::suspend(bool value) {
    paused = value;
    reset();
    keys.fill(false);
    pads.fill({});
    remote.drain();
    registration();
}
void Shortcuts::raw(void* input) {
    RAWINPUT info{};
    UINT size = sizeof info;
    if (!registered ||
        GetRawInputData(static_cast<HRAWINPUT>(input), RID_INPUT, &info, &size, sizeof(RAWINPUTHEADER)) ==
            UINT(-1) ||
        info.header.dwType != RIM_TYPEKEYBOARD)
        return;
    const auto& k = info.data.keyboard;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (learning == "key" && pid != GetCurrentProcessId() && !(k.Flags & RI_KEY_BREAK)) return;
    keyboard(k.VKey, !(k.Flags & RI_KEY_BREAK), textInput && pid == GetCurrentProcessId());
}
void Shortcuts::keyboardRemoved() {
    keys.fill(false);
    cancelPrefix("key:");
}
void Shortcuts::keyboard(unsigned code, bool pressed, bool editing) {
    if (code == VK_LCONTROL || code == VK_RCONTROL) code = VK_CONTROL;
    if (code == VK_LMENU || code == VK_RMENU) code = VK_MENU;
    if (code == VK_LSHIFT || code == VK_RSHIFT) code = VK_SHIFT;
    if (code >= 255 || !code || paused || keys[code] == pressed) return;
    keys[code] = pressed;
    if (!pressed) {
        const auto mod = code == VK_CONTROL ? "Ctrl+"
                         : code == VK_MENU  ? "Alt+"
                         : code == VK_SHIFT ? "Shift+"
                                            : "Win+";
        std::vector<Id> active;
        for (const auto& p : held)
            if (p.source.starts_with("key:") &&
                (modifier(code) ? p.source.find(mod) != Id::npos
                                : p.source.substr(p.source.find_last_of(":+") + 1) == std::to_string(code)))
                active.push_back(p.source);
        for (auto& key : active) release(key, false);
        return;
    }
    if (modifier(code)) return;
    Id input = "key:";
    if (keys[VK_CONTROL]) input += "Ctrl+";
    if (keys[VK_MENU]) input += "Alt+";
    if (keys[VK_SHIFT]) input += "Shift+";
    if (keys[VK_LWIN] || keys[VK_RWIN]) input += "Win+";
    input += std::to_string(code);
    if (learning == "key") return learned(input);
    if (editing) return;
    for (const auto& b : bindings)
        if (std::ranges::find(b.inputs, input) != b.inputs.end()) return down(b, input);
}
void Shortcuts::gamepad(unsigned index, unsigned buttons, std::array<double, 6> axes, bool online) {
    if (index >= pads.size() || paused) return;
    auto& pad = pads[index];
    auto prefix = "pad:" + std::to_string(index + 1) + ":";
    if (!online) {
        if (pad.online) {
            cancelPrefix(prefix);
            pad = {};
            notifyState();
        }
        return;
    }
    auto trigger = [&](unsigned bit, double value) {
        const unsigned mask = 1u << bit;
        if (value >= ((pad.buttons & mask) ? .4 : .6)) buttons |= mask;
    };
    trigger(16, axes[0]);
    trigger(17, axes[1]);
    for (unsigned i = 2; i < 6; ++i) {
        trigger(14 + 2 * i, -axes[i]);
        trigger(15 + 2 * i, axes[i]);
    }
    auto previous = pad;
    pad = {true, buttons, axes};
    if (!previous.online) return notifyState(); // don't trigger held buttons on reconnect
    if (previous.buttons != buttons) {
        const unsigned added = buttons & ~previous.buttons;
        if (added && learning == "pad") learned(prefix + chord(buttons));
        // An unrelated gameplay button must not release a held mic. Prefer
        // the longest chord completed by the same button edge.
        std::vector<std::pair<unsigned, const Binding*>> candidates;
        for (auto& b : bindings) {
            if (continuous(b.mode)) continue;
            for (auto& input : b.inputs) {
                if (!input.starts_with(prefix) && !input.starts_with("pad:*:")) continue;
                unsigned mask = buttonMask(std::string_view(input).substr(6));
                if (!mask) continue;
                if ((buttons & mask) != mask)
                    release(prefix + chord(mask), false);
                else if (mask & added)
                    candidates.emplace_back(mask, &b);
            }
        }
        std::ranges::stable_sort(
            candidates, [](auto& a, auto& b) { return std::popcount(a.first) > std::popcount(b.first); });
        unsigned used = 0;
        for (auto [mask, b] : candidates)
            if (!(mask & added & used)) {
                down(*b, prefix + chord(mask));
                used |= mask;
            }
    }
    for (int i = 0; i < 6; ++i) {
        auto value = axes[i];
        if (value == previous.axes[i]) continue;
        if (learning == "axis" && std::abs(value) > .65 && std::abs(previous.axes[i]) <= .65)
            learned(prefix + axisNames[i]);
        if (!learning.empty() || scene != session.currentScene()) continue;
        for (auto& b : bindings) {
            if (b.mode != "absolute") continue;
            for (auto& input : b.inputs)
                if (input == prefix + axisNames[i] || input == Id("pad:*:") + axisNames[i])
                    dispatch(b, prefix + axisNames[i], "value", i < 2 ? value : (value + 1) * .5);
        }
    }
}
void Shortcuts::external(const RemoteEvent& e, std::uint64_t now) {
    if (e.kind == "cancel" && e.target.empty()) {
        if (e.source == "remote") {
            cancelPrefix("ws:");
            cancelPrefix("osc:");
        } else
            cancelPrefix(e.source + ":");
        return;
    }
    if (paused || scene != session.currentScene() || now > e.time + 1500) return;
    bool osc = e.source == "osc";
    if (!learning.empty()) {
        if (osc && learning == "osc") learned("osc:" + e.target);
        return;
    }
    const Binding* match = nullptr;
    bool pulse = false;
    if (osc) {
        for (auto& b : bindings)
            for (auto& input : b.inputs)
                if (input == "osc:" + e.target || input == "pulse:" + e.target) {
                    match = &b;
                    pulse = input.starts_with("pulse:");
                }
    } else {
        match = lookup(e.target);
        if (!match)
            for (auto& b : bindings)
                if (b.remote && b.name == e.target) {
                    if (match) return remote.reject(e.source, "ambiguous");
                    match = &b;
                }
    }
    if (!match || (!osc && !match->remote)) return remote.reject(e.source, "unknown");
    auto& b = *match;
    auto source = osc ? "osc:" + e.target : e.source + ":" + b.id;
    if (b.mode == "absolute" && e.kind == "value")
        return dispatch(b, source, "value", std::clamp(e.value, 0., 1.));
    if (b.mode == "relative" && (e.kind == "delta" || (osc && e.kind == "value")))
        return dispatch(b, source, "delta", std::clamp(e.value, -1024., 1024.));
    if (continuous(b.mode)) return remote.reject(e.source, "mode");
    if (pulse || e.kind == "fire") {
        if (momentary(b.mode) || b.mode == "both" || b.mode == "release")
            return remote.reject(e.source, "mode");
        return dispatch(b, source, "fire");
    }
    if (e.kind == "down" || (osc && e.value >= .6)) return down(b, source, e.time + 2000);
    if (e.kind == "up" || e.kind == "cancel" || (osc && e.value <= .4))
        return release(source, e.kind == "cancel");
    if (!osc) remote.reject(e.source, "mode");
}
void Shortcuts::expire(std::uint64_t now) {
    std::vector<Id> expired;
    for (auto& p : held)
        if (p.deadline && now >= p.deadline) expired.push_back(p.source);
    for (auto& source : expired) release(source, true);
}
void Shortcuts::tick() {
    auto now = GetTickCount64();
    expire(now);
    auto events = remote.drain();
    if (paused) return;
    if (window && (wantPad || learning == "pad" || learning == "axis")) {
        for (unsigned i = 0; i < pads.size(); ++i) {
            auto& pad = pads[i];
            if (now < pad.retry) continue;
            XINPUT_STATE state{};
            bool online = XInputGetState(i, &state) == ERROR_SUCCESS;
            auto& p = state.Gamepad;
            gamepad(i, p.wButtons,
                    {p.bLeftTrigger / 255., p.bRightTrigger / 255., stick(p.sThumbLX), stick(p.sThumbLY),
                     stick(p.sThumbRX), stick(p.sThumbRY)},
                    online);
            if (!online) pad.retry = now + 1000;
        }
    }
    // Collapse absolute updates and add relative steps within a frame, but
    // never coalesce press/release edges or cross a discrete command.
    std::map<std::pair<Id, Id>, RemoteEvent*> latest;
    for (auto& e : events) {
        bool delta = e.kind == "delta";
        bool analog = delta || e.kind == "value";
        if (analog && e.source == "osc") {
            analog = false;
            for (auto& b : bindings)
                if (continuous(b.mode) && std::ranges::find(b.inputs, "osc:" + e.target) != b.inputs.end()) {
                    delta = b.mode == "relative";
                    analog = true;
                    break;
                }
        }
        if (!analog) {
            latest.clear();
            continue;
        }
        auto& prior = latest[{e.source, e.target}];
        if (prior && prior->kind == e.kind) {
            if (delta) e.value += prior->value;
            prior->kind.clear();
        }
        prior = &e;
    }
    for (auto& e : events)
        if (!e.kind.empty()) external(e, now);
    if (remote.status() != status) notifyState();
}
} // namespace kotoa
