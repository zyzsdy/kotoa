// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Remote.h"
#include "Session.h"
#include <array>

namespace kotoa {
// Only the desktop message thread touches this state. The network worker has
// no access to the engine, HWNDs or WebView.
class Shortcuts {
  public:
    Shortcuts(Session& s, Send deliver, void* window = nullptr);
    ~Shortcuts();
    void configure(const Value& msg);
    void learn(const Text& device);
    void raw(void* input);
    void tick();
    void reset();
    void suspend(bool paused);
    void publish(const Value& state);
    void keyboard(unsigned code, bool pressed, bool editing = false);
    void keyboardRemoved();
    void gamepad(unsigned index, unsigned buttons, std::array<double, 6> axes, bool online);
    void external(const RemoteEvent& event, std::uint64_t now);
    void expire(std::uint64_t now);
    void typing(bool active) { textInput = active; }
    void failed(const Id& source) { remote.reject(source, "unavailable"); }

  private:
    struct Binding {
        Id id, name, mode;
        std::vector<Id> inputs;
        Value edits;
        bool remote = false, panic = false;
    };
    struct Press {
        Id source, id;
        std::uint64_t deadline;
    };
    struct Pad {
        bool online = false;
        unsigned buttons = 0;
        std::array<double, 6> axes{};
        std::uint64_t retry = 0;
    };
    Session& session;
    Send post;
    void* window;
    Remote remote;
    RemoteStatus status;
    Id scene, learning;
    int epoch = 0;
    bool textInput = false, registered = false, wantKeyboard = false, wantPad = false, paused = false;
    std::vector<Binding> bindings;
    std::vector<Press> held;
    std::vector<Id> layers;
    std::array<bool, 256> keys{};
    std::array<Pad, 4> pads{};
    void registration();
    void notifyState();
    void learned(const Id& input);
    bool applyHeld();
    const Binding* lookup(const Id& id) const;
    void dispatch(const Binding& b, const Id& source, const Id& phase, double value = 1);
    void down(const Binding& b, const Id& source, std::uint64_t until = 0);
    void release(const Id& source, bool cancel);
    void cancelPrefix(const Id& prefix);
};
} // namespace kotoa
