// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Devices.h"
#include "Racks.h"

namespace kotoa {
Graph parseScene(const Value& scene);

class Session {
  public:
    Session(File root, Send deliver, bool safeMode = false, bool autoConnect = true, DeviceAccess io = {});
    ~Session();
    void command(const Value& msg);
    bool flush();
    bool shutdown();
    void tick();
    void addPluginFolder(const File& file) { plugins.changeFolders(file); }
    void suspend(const Text& reason);
    bool setHeld(const Id& scene, const Value& edits);
    const Id& currentScene() const { return sceneId; }
    bool muted() const { return engine.panic.load(); }
    void miniState(bool horizontal);
    int pins() const;
    bool monitoring() const { return last["loudnessSource"].toString().isNotEmpty(); }
    bool ready() const { return plan != nullptr; }
    unsigned long long frames() const { return engine.rendered.load(); }

  private:
    Value connectionState(bool panic) const;
    bool saveState(const Value& connections);
    std::shared_ptr<Plan> buildPlan(const Graph&, const Racks::Rack&);
    void setVst2Enabled(bool enabled);
    Racks::Rack prepare(const Id& id, const Graph& graph, bool force);
    void sync(const Value& scene, bool force, int tx, const Id& copyFrom = {});
    void snapshot(int tx);
    void meters();
    void process(std::stop_token stop);
    void fail(int tx, const Text& reason, const std::vector<Id>& path);
    Send post;
    File connectionFile;
    bool autoConnect;
    Plugins plugins;
    Engine engine;
    RenderClock clock{engine};
    Devices devices;
    Racks racks{plugins};
    std::map<Id, Racks::Rack> scenes;
    std::shared_ptr<Plan> plan;
    Value last;
    Value held;
    Id sceneId;
    std::atomic<bool> clockFailed{};
    bool clockStopped = false;
    bool latencyChanged = false;
    std::set<Id> failedPlugins;
    std::jthread audio;
    double lastDevices = 0;
    double lastTelemetry = 0;
    double lastLoudness = 0;
    bool horizontal = false;
    bool subscribed = false;
};
} // namespace kotoa
