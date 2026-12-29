// SPDX-License-Identifier: AGPL-3.0-only
#include "Plugins.h"
#include <windows.h>
#include <chrono>

namespace kotoa {
namespace {
Text typeOf(const juce::PluginDescription& desc) {
    return "vst:" + Text::toHexString(desc.createIdentifierString().hashCode64());
}
Value busesOf(juce::AudioPluginInstance& instance) {
    Value buses = array();
    for (int i = 1; i < instance.getBusCount(true) && i <= 16; ++i) {
        const auto* bus = instance.getBus(true, i);
        int count = bus->getDefaultLayout().size();
        if (!count) count = bus->getLastEnabledLayout().size();
        if (count < 1 || count > 2) continue;
        buses.append(object({{"index", i}, {"channels", count}, {"name", bus->getName()}}));
    }
    return buses;
}
Text moduleRoot(bool common) {
    const Text base =
        juce::SystemStats::getEnvironmentVariable(common ? "CommonProgramFiles" : "LOCALAPPDATA", {});
    return base + (common ? "\\VST3" : "\\Programs\\Common\\VST3");
}
std::vector<File> defaultFolders() {
    return {File(moduleRoot(true)), File(moduleRoot(false))};
}
Value folderNames(const std::vector<File>& folders) {
    auto paths = array();
    for (const auto& folder : folders) paths.append(folder.getFullPathName());
    return paths;
}
void discover(const File& folder, std::vector<File>& list, std::stop_token stop, int depth = 0) {
    if (depth > 12 || stop.stop_requested()) return;
    for (const auto& file :
         juce::RangedDirectoryIterator(folder, false, "*", File::findFilesAndDirectories)) {
        if (stop.stop_requested()) return;
        const auto child = file.getFile();
        if (child.isSymbolicLink()) continue;
        if (child.hasFileExtension("vst3"))
            list.push_back(child);
        else if (file.isDirectory())
            discover(child, list, stop, depth + 1);
    }
}
Value scanChild(const File& module, std::stop_token stop) {
    const auto executable = File::getSpecialLocation(File::currentExecutableFile).getFullPathName();
    juce::TemporaryFile temp(".json");
    const Text command = executable.quoted() + " --probe " + module.getFullPathName().quoted() + " " +
                         temp.getFile().getFullPathName().quoted();
    auto cmd = command.toWideCharPointer();
    std::wstring line(cmd);
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION process{};
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    if (!CreateProcessW(executable.toWideCharPointer(), line.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return {};
    CloseHandle(process.hThread);
    int timeout = 300;
    while (WaitForSingleObject(process.hProcess, 100) == WAIT_TIMEOUT) {
        if (stop.stop_requested() || --timeout == 0) {
            TerminateProcess(process.hProcess, ERROR_TIMEOUT);
            WaitForSingleObject(process.hProcess, 2000);
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    if (code != 0 || temp.getFile().getSize() > 16 * 1024 * 1024) return {};
    return juce::JSON::parse(temp.getFile());
}
} // namespace

Vst::Vst(std::unique_ptr<juce::AudioPluginInstance> p) : processor(std::move(p)) {}
Vst::~Vst() {
    if (prepared) processor->releaseResources();
}
bool Vst::prepare(Slot& slot, int rate, int channels, const File& snapshot) {
    if (processor->getBusCount(true) < 1 || processor->getBusCount(false) < 1) return false;
    processor->releaseResources();
    if (snapshot.existsAsFile() && snapshot.getSize() <= 64 * 1024 * 1024) {
        juce::MemoryBlock bytes;
        if (snapshot.loadFileAsData(bytes) && bytes.getSize())
            processor->setStateInformation(bytes.getData(), int(bytes.getSize()));
    }
    auto layout = processor->getBusesLayout();
    auto set = [](int n) { return n == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo(); };
    for (auto& bus : layout.inputBuses) bus = juce::AudioChannelSet::disabled();
    for (auto& bus : layout.outputBuses) bus = juce::AudioChannelSet::disabled();
    layout.inputBuses.getReference(0) = set(channels);
    layout.outputBuses.getReference(0) = set(channels);
    for (const auto& bus : slot.buses) {
        if (bus.index < 1 || bus.index >= layout.inputBuses.size()) return false;
        layout.inputBuses.getReference(bus.index) = set(bus.channels);
    }
    if (!processor->setBusesLayout(layout)) return false;
    mainChannels = channels;
    for (const auto& bus : slot.buses) {
        if (processor->getChannelCountOfBus(true, bus.index) != bus.channels) return false;
        auxOffsets.push_back(processor->getChannelIndexInProcessBlockBuffer(true, bus.index, 0));
    }
    processor->setRateAndBufferSizeDetails(rate, maxBlock);
    processor->prepareToPlay(rate, maxBlock);
    prepared = true;
    const int count = std::max(processor->getTotalNumInputChannels(), processor->getTotalNumOutputChannels());
    if (count < channels || count > 30) return false;
    buffer.setSize(count, maxBlock);
    buffer.clear();
    midi.ensureSize(4096);
    return true;
}
int Vst::latency() const noexcept {
    return processor->getLatencySamples();
}

void Vst::process(Block& audio, int n, std::span<Auxiliary> aux) noexcept {
    if (fault.load() || busy.test_and_set(std::memory_order_acquire)) return;
    try {
        const auto count = buffer.getNumChannels();
        bool valid = n > 0 && n <= maxBlock && processor->getTotalNumInputChannels() == count &&
                     processor->getTotalNumOutputChannels() == mainChannels &&
                     processor->getMainBusNumInputChannels() == mainChannels &&
                     processor->getMainBusNumOutputChannels() == mainChannels &&
                     auxOffsets.size() == aux.size();
        // Some editors change the processor layout after prepareToPlay. Never
        // write keys to a channel that has become part of the main bus.
        for (std::size_t i = 0; valid && i < aux.size(); ++i) {
            const auto& bus = aux[i];
            valid = bus.index > 0 && bus.index < processor->getBusCount(true) &&
                    auxOffsets[i] >= mainChannels && auxOffsets[i] + bus.channels <= count &&
                    processor->getChannelCountOfBus(true, bus.index) == bus.channels &&
                    processor->getChannelIndexInProcessBlockBuffer(true, bus.index, 0) == auxOffsets[i];
        }
        if (!valid) {
            fault.store(true);
            busy.clear(std::memory_order_release);
            return;
        }
        // Non-owning view over the preallocated channels, with the actual frame count.
        auto* const* data = buffer.getArrayOfWritePointers();
        juce::AudioBuffer<float> view(data, count, n);
        view.clear();
        view.setNotClear();
        for (int c = 0; c < mainChannels; ++c) std::copy_n(audio[c].data(), n, data[c]);
        for (std::size_t i = 0; i < aux.size(); ++i) {
            if (!aux[i].connected) continue;
            for (int c = 0; c < aux[i].channels; ++c)
                std::copy_n(aux[i].buffer[c].data(), n, data[auxOffsets[i] + c]);
        }
        midi.clear();
        processor->processBlock(view, midi);
        for (int c = 0; c < mainChannels; ++c) std::copy_n(data[c], n, audio[c].data());
    } catch (...) {
        fault.store(true);
    }
    busy.clear(std::memory_order_release);
}

bool Vst::snapshot(const File& state) {
    if (fault.load()) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(40);
    while (busy.test_and_set(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::yield();
    }
    juce::MemoryBlock block;
    try {
        processor->getStateInformation(block);
    } catch (...) {
        fault.store(true);
    }
    busy.clear(std::memory_order_release);
    if (!block.getSize() || block.getSize() > 64 * 1024 * 1024) return false;
    state.getParentDirectory().createDirectory();
    return state.replaceWithData(block.getData(), block.getSize());
}

class Editor final : public juce::DocumentWindow {
  public:
    bool closed = false;
    Editor(juce::AudioProcessor& p, bool visible = true)
        : DocumentWindow(p.getName(), juce::Colour(0xff151921), closeButton, false) {
        setUsingNativeTitleBar(true);
        auto* editor = p.hasEditor() ? p.createEditorAndMakeActive() : nullptr;
        if (!editor) editor = new juce::GenericAudioProcessorEditor(p);
        setContentOwned(editor, true);
        setResizable(editor->isResizable(), false);
        centreWithSize(getWidth(), getHeight());
        if (visible) {
            addToDesktop();
            setVisible(true);
            toFront(true);
        }
    }
    void closeButtonPressed() override {
        setVisible(false);
        closed = true;
    }
};

Plugins::Plugins(File folder, Send post, bool safeMode)
    : root(std::move(folder)), send(std::move(post)), safe(safeMode) {
    const auto paths = juce::JSON::parse(root.getChildFile("vst-paths.json"));
    if (const auto* list = paths.getArray()) {
        for (const auto& path : *list) {
            if (path.isString() && File::isAbsolutePath(path.toString()))
                folders.emplace_back(path.toString());
            else
                invalidFolders = true;
        }
    } else if (root.getChildFile("vst-paths.json").exists())
        invalidFolders = true;
    else
        folders = defaultFolders();
    if (!safe) load(juce::JSON::parse(root.getChildFile("catalog.json")));
}
Plugins::~Plugins() {
    worker.request_stop();
    if (worker.joinable()) worker.join();
    closeAll();
}
Value Plugins::probe(const File& module) {
    juce::VST3PluginFormat fmt;
    juce::OwnedArray<juce::PluginDescription> found;
    fmt.findAllTypesForFile(found, module.getFullPathName());
    Value result = array();
    for (const auto* desc : found) {
        if (desc->isInstrument || desc->numInputChannels < 1 || desc->numOutputChannels < 1) continue;
        Text why;
        auto plugin = fmt.createInstanceFromDescription(*desc, clockRate, maxBlock, why);
        if (!plugin || !plugin->getBusCount(true) || !plugin->getBusCount(false)) continue;
        auto info = object({{"type", typeOf(*desc)},
                            {"name", desc->name},
                            {"vendor", desc->manufacturerName},
                            {"category", desc->category},
                            {"buses", busesOf(*plugin)}});
        result.append(object({{"effect", info}, {"xml", desc->createXml()->toString()}}));
    }
    return result;
}

bool Plugins::allowed(const File& file) const {
    return file.hasFileExtension("vst3") &&
           std::any_of(folders.begin(), folders.end(), [&](const File& dir) { return file.isAChildOf(dir); });
}
std::vector<File> Plugins::findModules(const std::vector<File>& roots, std::stop_token stop) {
    std::vector<File> modules;
    for (const auto& dir : roots) discover(dir, modules, stop);
    std::sort(modules.begin(), modules.end());
    modules.erase(std::unique(modules.begin(), modules.end()), modules.end());
    return modules;
}
void Plugins::changeFolders(const File& add, int remove) {
    if (worker.joinable()) return error(send, Text::fromUTF8("请等待插件扫描结束"));
    auto next = folders;
    if (add != File{}) {
        if (!add.isDirectory() || add.hasFileExtension("vst3"))
            return error(send, Text::fromUTF8("请选择包含插件的文件夹"));
        if (std::find(next.begin(), next.end(), add) != next.end())
            return error(send, Text::fromUTF8("该目录已经在列表中"));
        next.push_back(add);
    } else if (remove >= 0) {
        if (size_t(remove) >= next.size()) return;
        next.erase(next.begin() + remove);
    } else
        next = defaultFolders();
    if (!root.getChildFile("vst-paths.json").replaceWithText(json(folderNames(next))))
        return error(send, Text::fromUTF8("无法保存扫描目录"));
    invalidFolders = false;
    folders = std::move(next);
    if (!safe) load(juce::JSON::parse(root.getChildFile("catalog.json")));
    catalog();
}
void Plugins::load(const Value& data) {
    entries.clear();
    descriptions.clear();
    cache = data;
    if (const auto* list = cache.getArray())
        for (const auto& item : *list) {
            if (auto xml = juce::parseXML(item["xml"].toString())) {
                juce::PluginDescription desc;
                if (!desc.loadFromXml(*xml) || !allowed(File(desc.fileOrIdentifier))) continue;
                const auto key = typeOf(desc).toStdString();
                if (descriptions.contains(key)) continue;
                descriptions.emplace(key, desc);
                entries.add(item["effect"]);
            }
        }
}
void Plugins::catalog() {
    if (invalidFolders) {
        error(send, Text::fromUTF8("扫描目录配置损坏，请在全局设置中重新选择"));
        invalidFolders = false;
    }
    send(object({{"type", "catalog"},
                 {"list", Value(entries)},
                 {"folders", folderNames(folders)},
                 {"scanning", progress},
                 {"failures", failures},
                 {"safe", safe}}));
}

void Plugins::scan() {
    if (safe) {
        error(send, Text::fromUTF8("安全模式已停用第三方插件扫描"));
        return;
    }
    if (worker.joinable() || folders.empty()) return;
    progress = Text::fromUTF8("查找插件…");
    catalog();
    worker = std::jthread([this](std::stop_token stop) {
        const auto modules = findModules(folders, stop);
        int skipped = 0;
        Value list = array();
        for (const auto& file : modules) {
            if (stop.stop_requested()) return;
            {
                std::scoped_lock lock(mutex);
                put(result = object(), "current", file.getFileNameWithoutExtension());
            }
            const Value data = scanChild(file, stop);
            if (auto* items = data.getArray()) {
                for (const auto& item : *items) list.append(item);
            } else
                ++skipped;
        }
        std::scoped_lock lock(mutex);
        result = object({{"list", list}, {"skipped", skipped}});
    });
}

File Plugins::stateFile(const Id& scene, const Slot& slot) const {
    const Text key = Text(scene) + "/" + Text(slot.id) + "/" + Text(slot.type);
    return root.getChildFile("States").getChildFile(Text::toHexString(key.hashCode64()) + ".bin");
}
void Plugins::deleteStates(const Id& scene, const Graph& graph) {
    bool failed = false;
    for (const auto& n : graph.nodes)
        for (const auto& slot : n.slots) {
            if (!slot.type.starts_with("vst:")) continue;
            const auto file = stateFile(scene, slot);
            if (file.existsAsFile() && !file.deleteFile()) failed = true;
        }
    if (failed) error(send, Text::fromUTF8("场景已删除，部分插件状态文件未能移除"));
}
void Plugins::copyStates(const Id& from, const Id& to, const Graph& graph) {
    for (const auto& n : graph.nodes)
        for (const auto& slot : n.slots) {
            const auto source = stateFile(from, slot);
            if (source.existsAsFile()) source.copyFileTo(stateFile(to, slot));
        }
}
std::unique_ptr<Effect> Plugins::create(Slot& slot, int rate, int channels, const Id& scene) {
    if (!slot.type.starts_with("vst:")) return builtin(slot, rate, channels);
    if (safe) {
        slot.error = "安全模式 · 未加载第三方插件";
        return {};
    }
    auto it = descriptions.find(slot.type);
    slot.error = "缺失插件";
    if (it == descriptions.end() || !File(it->second.fileOrIdentifier).exists()) return {};
    try {
        Text why;
        auto p = format.createInstanceFromDescription(it->second, rate, maxBlock, why);
        if (!p) {
            slot.error = "缺失插件或加载失败";
            return {};
        }
        auto fx = std::make_unique<Vst>(std::move(p));
        if (!fx->prepare(slot, rate, channels, stateFile(scene, slot))) {
            slot.error = "插件不接受当前声道或侧链布局";
            return {};
        }
        slot.error.clear();
        return fx;
    } catch (...) {
        slot.error = "插件初始化失败";
        return {};
    }
}

void Plugins::open(const Id& id, Plan& plan) {
    if (auto it = editors.find(id); it != editors.end()) {
        it->second->toFront(true);
        return;
    }
    auto* fx = dynamic_cast<Vst*>(plan.plugin(id).effect.get());
    if (!fx) {
        error(send, Text::fromUTF8("此插件不可用"));
        return;
    }
    editors[id] = std::make_unique<Editor>(*fx->processor);
    send(object({{"type", "editor"}, {"id", Text(id)}, {"open", true}}));
}
void Plugins::closeAll() {
    for (const auto& [id, editor] : editors)
        send(object({{"type", "editor"}, {"id", Text(id)}, {"open", false}}));
    editors.clear();
}
bool Plugins::save(Plan* plan, const Id& scene) {
    if (!plan) return true;
    bool ok = true;
    for (const auto& n : plan->config().nodes)
        for (const auto& slot : n.slots) {
            if (auto* fx = dynamic_cast<Vst*>(plan->plugin(slot.id).effect.get()))
                if (!fx->snapshot(stateFile(scene, slot))) ok = false;
        }
    return ok;
}

void Plugins::poll(Plan* plan, const Id& scene) {
    bool changed = false;
    for (auto it = editors.begin(); it != editors.end();) {
        if (!it->second->closed) {
            ++it;
            continue;
        }
        send(object({{"type", "editor"}, {"id", Text(it->first)}, {"open", false}}));
        it = editors.erase(it);
        changed = true;
    }
    if (changed) save(plan, scene);
    Value item;
    {
        std::scoped_lock lock(mutex);
        item = std::move(result);
        result = Value();
    }
    if (item["list"].isArray()) {
        if (worker.joinable()) worker.join();
        progress = Text();
        failures = int(item["skipped"]);
        load(item["list"]);
        if (!root.getChildFile("catalog.json").replaceWithText(json(cache)))
            error(send, Text::fromUTF8("插件列表无法写入用户目录"));
        catalog();
    } else if (!item["current"].isVoid()) {
        progress = item["current"].toString();
        catalog();
    }
}
} // namespace kotoa
