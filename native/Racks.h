// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Plugins.h"
#include <set>

namespace kotoa {
// The control thread owns the bindings. Only the active Plan sees the effects.
// Distinct slots within a scene always require distinct signal histories.
class Racks {
    struct Format {
        Id type;
        int rate, channels;
        std::vector<Bus> buses;
        auto operator<=>(const Format&) const = default;
    };
    struct Preset {
        juce::MemoryBlock bytes;
        std::vector<float> values;
        bool decoded = false;
        // Cache a proven parameter-only transition, without retaining any
        // deleted scene or forming a reference cycle.
        mutable std::weak_ptr<const Preset> verifiedFrom;
    };
    using Settings = std::shared_ptr<const Preset>;
    struct Instance {
        std::shared_ptr<Effect> effect;
        Settings initial, current;
        std::vector<std::weak_ptr<const Preset>> presets;
        Settings share(Settings);
    };
    struct Binding {
        Format format;
        std::shared_ptr<Instance> instance;
        Settings preset;
        File file;
        std::string error;
        bool stored = false, dirty = false, vst2 = false;
    };

  public:
    using Rack = std::map<Id, std::shared_ptr<Binding>>;
    explicit Racks(Plugins& host) : plugins(host) {}
    Rack prepare(const Id& id, const Graph& graph, const Rack& previous, bool force);
    static Rack vst2Bindings(const Rack&);
    bool refreshVst2(const Id&, Rack&);
    static std::shared_ptr<Effect> bind(const Rack&, Slot&);
    static bool matches(const Rack&, const Plan&);
    // Call with the audio thread outside the graph (or before startup).
    static void capture(const Rack&);
    static void recall(const Rack&);
    static bool save(const Rack&);
    static void trim(const std::map<Id, Rack>& scenes, const Id& active);

  private:
    std::shared_ptr<Binding> makeBinding(const Id&, Slot, int rate, int channels, std::set<Instance*>&);
    static Settings read(Instance&);
    static void apply(Binding&);
    std::shared_ptr<Instance> acquire(Slot&, const Format&, const std::set<Instance*>& used);
    Plugins& plugins;
    std::map<Format, std::vector<std::weak_ptr<Instance>>> pool;
};
} // namespace kotoa
