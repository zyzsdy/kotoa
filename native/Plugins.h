// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Common.h"
#include <mutex>

namespace kotoa {
struct Vst final : Effect {
    std::unique_ptr<juce::AudioPluginInstance> processor;
    explicit Vst(std::unique_ptr<juce::AudioPluginInstance>);
    ~Vst() override;
    bool prepare(Slot&, int rate, int channels, const File& snapshot);
    void process(Block& audio, int frames, std::span<Auxiliary> aux) noexcept override;
    int latency() const noexcept override;
    bool snapshot(const File& state);
    bool failed() const noexcept override { return fault.load(); }

  private:
    juce::AudioBuffer<float> buffer;
    juce::MidiBuffer midi;
    std::vector<int> auxOffsets;
    int mainChannels = 0;
    std::atomic<bool> fault{false};
    std::atomic_flag busy{};
    bool prepared = false;
};

class Editor;
class Plugins {
  public:
    explicit Plugins(File root, Send send, bool safeMode = false);
    ~Plugins();
    void open(const Id& id, Plan& plan);
    void closeAll();
    bool save(Plan* plan, const Id& scene);
    void deleteStates(const Id& scene, const Graph& graph);
    void copyStates(const Id& from, const Id& to, const Graph& graph);
    std::unique_ptr<Effect> create(Slot& slot, int rate, int channels, const Id& scene);
    void catalog();
    void scan();
    void changeFolders(const File& add, int remove = -1);
    static std::vector<File> findModules(const std::vector<File>& roots, std::stop_token stop = {});
    void poll(Plan* plan, const Id& scene);
    static Value probe(const File& module);
    static Value check(const File& module, const File& folder);

  private:
    File stateFile(const Id& scene, const Slot& slot) const;
    File root;
    std::vector<File> folders;
    bool allowed(const File&) const;
    Send send;
    const bool safe;
    juce::VST3PluginFormat format;
    std::map<Id, std::unique_ptr<Editor>> editors;
    std::map<Id, juce::PluginDescription> descriptions;
    juce::Array<Value> entries;
    Value cache, result;
    std::mutex mutex;
    Text progress;
    int failures = 0;
    bool invalidFolders = false;
    std::jthread worker;
    void load(const Value& cache);
};
} // namespace kotoa
