// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Common.h"
#include <mutex>
#include <set>

namespace kotoa {
struct Vst final : Effect, private juce::AudioPlayHead, private juce::AudioProcessorListener {
    std::unique_ptr<juce::AudioPluginInstance> processor;
    explicit Vst(std::unique_ptr<juce::AudioPluginInstance>);
    ~Vst() override;
    bool prepare(Slot&, int rate, int channels, const File& snapshot);
    void process(Block& audio, int frames, std::span<Auxiliary> aux) noexcept override;
    int latency() const noexcept override;
    static constexpr auto maxStateBytes = 64 * 1024 * 1024;
    bool readSnapshot(const File&, juce::MemoryBlock&) const;
    bool restore(const juce::MemoryBlock&);
    bool snapshot(const File& state);
    void flushParameters();
    // Native editors can change private state without reporting a parameter.
    void markEdited() noexcept { edited.store(true, std::memory_order_relaxed); }
    bool needsSnapshot() const noexcept { return edited.load(std::memory_order_relaxed); }
    void captured() noexcept { edited.store(false, std::memory_order_relaxed); }
    bool failed() const noexcept override { return fault.load(); }

  private:
    void audioProcessorParameterChanged(juce::AudioProcessor*, int, float) override { markEdited(); }
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override { markEdited(); }
    std::atomic<bool> edited{};
    juce::Optional<PositionInfo> getPosition() const override;
    std::shared_ptr<void> module;
    bool fixedPins = false;
    juce::int64 position = 0;
    int sampleRate = 0;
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
    void closeEditor(const Id&);
    void closeAll();
    bool save(Plan* plan, const Id& scene);
    File stateFile(const Id& scene, const Slot& slot) const;
    void deleteStates(const Id& scene, const Graph& graph);
    bool copyStates(const Id& from, const Id& to, const Graph& graph);
    std::unique_ptr<Effect> create(Slot& slot, int rate, int channels, const Id& scene);
    void catalog();
    void scan();
    void changeFolders(const File& add, int remove = -1);
    bool vst2Enabled() const { return legacyEnabled; }
    bool isVst2(const Slot&) const;
    bool scanning() const { return worker.joinable(); }
    void setVst2Enabled(bool);
    static std::vector<File> findModules(const std::vector<File>& roots, bool includeVst2 = false,
                                         std::stop_token stop = {},
                                         std::vector<File>* incompatible = nullptr);
    void poll(Plan* plan, const Id& scene);
    static Value probe(const File& module, const File& progressFile = {});
    static Value check(const File& module, const File& state, const Text& effectName = {});

  private:
    File root;
    std::vector<File> folders;
    bool useDefaultFolders = true, legacyEnabled = false;
    std::set<Id> legacyTypes;
    bool writeSettings(const std::vector<File>&, bool defaults, bool vst2) const;
    bool allowed(const juce::PluginDescription&) const;
    static std::unique_ptr<juce::AudioPluginFormat> formatFor(const File&);
    Send send;
    const bool safe;
    std::map<Id, std::unique_ptr<Editor>> editors;
    std::map<Id, juce::PluginDescription> descriptions;
    juce::Array<Value> entries;
    Value cache, result;
    std::mutex mutex;
    Text progress;
    Value skipped = array();
    bool invalidFolders = false;
    bool invalidCatalog = false;
    std::jthread worker;
    void load(Value data);
};
} // namespace kotoa
