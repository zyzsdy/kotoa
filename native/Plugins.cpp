// SPDX-License-Identifier: AGPL-3.0-only
#include "Plugins.h"
#include <windows.h>
#include <chrono>

namespace kotoa {
namespace {
Text typeOf(juce::PluginDescription desc) {
    // JUCE includes format, path and class ID. Preserve existing VST3 IDs
    // and never share snapshots between two formats of the same product.
    // VST2 install paths often differ only in case (VSTPlugins/VSTPlugIns).
    if (desc.pluginFormatName == juce::VSTPluginFormat::getFormatName()) {
        desc.fileOrIdentifier = desc.fileOrIdentifier.toLowerCase();
        desc.name = desc.name.toLowerCase();
    }
    return "vst:" + Text::toHexString(desc.createIdentifierString().hashCode64());
}
Text formatLabel(const juce::PluginDescription& desc) {
    return desc.pluginFormatName == juce::VSTPluginFormat::getFormatName() ? "VST2" : "VST3";
}
bool validEffect(const Value& effect) {
    const auto validWidth = [](const Value& width) {
        return width.isInt() && (int(width) == 1 || int(width) == 2);
    };
    const auto* buses = effect["buses"].getArray();
    if (!buses || buses->size() > 16 || !effect["vendor"].isString() || !effect["category"].isString() ||
        !effect["name"].isString() || effect["name"].toString().trim().isEmpty())
        return false;
    int last = 0;
    for (const auto& bus : *buses) {
        if (!bus["index"].isInt() || int(bus["index"]) <= last || int(bus["index"]) > 16 ||
            !validWidth(bus["channels"]) || !bus["name"].isString())
            return false;
        last = int(bus["index"]);
    }
    // Catalogs created before the multi-format scanner had no layout hints.
    if (!effect.hasProperty("layouts")) return true;
    const auto* layouts = effect["layouts"].getArray();
    return layouts && !layouts->isEmpty() && layouts->size() <= 2 &&
           std::all_of(layouts->begin(), layouts->end(), validWidth);
}
Value busesOf(juce::AudioPluginInstance& instance, std::vector<Bus>& inputs) {
    Value buses = array();
    for (int i = 1; i < instance.getBusCount(true) && i <= 16; ++i) {
        const auto* bus = instance.getBus(true, i);
        int count = bus->getDefaultLayout().size();
        if (!count) count = bus->getLastEnabledLayout().size();
        if (count < 1 || count > 2) continue;
        inputs.push_back({i, count});
        buses.append(object({{"index", i}, {"channels", count}, {"name", bus->getName()}}));
    }
    return buses;
}
bool configureLayout(juce::AudioPluginInstance& instance, int channels, const std::vector<Bus>& inputs,
                     bool fixedPins) {
    auto layout = instance.getBusesLayout();
    if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty()) return false;
    auto set = [](int n) { return n == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo(); };
    for (auto& bus : layout.inputBuses) bus = juce::AudioChannelSet::disabled();
    for (auto& bus : layout.outputBuses) bus = juce::AudioChannelSet::disabled();
    layout.inputBuses.getReference(0) = set(channels);
    layout.outputBuses.getReference(0) = set(channels);
    int count = channels;
    for (const auto& bus : inputs) {
        if (bus.index < 1 || bus.index >= layout.inputBuses.size()) return false;
        layout.inputBuses.getReference(bus.index) = set(bus.channels);
        count += bus.channels;
    }
    // JUCE accepts any smaller VST2 layout by silencing extra pins. This
    // would incorrectly classify a fixed 5.1 meter as a stereo one.
    return count <= 30 &&
           (fixedPins ? instance.getBusesLayout() == layout : instance.setBusesLayout(layout)) &&
           instance.getTotalNumInputChannels() == count && instance.getTotalNumOutputChannels() == channels &&
           instance.getMainBusNumInputChannels() == channels &&
           instance.getMainBusNumOutputChannels() == channels;
}
struct LayoutInfo {
    Value channels = array();
    Value buses = array();
};
LayoutInfo inspectLayouts(juce::AudioPluginInstance& plugin, bool fixedPins) {
    LayoutInfo info;
    std::vector<Bus> inputs;
    info.buses = busesOf(plugin, inputs);
    for (const int channels : {1, 2})
        if (configureLayout(plugin, channels, inputs, fixedPins)) info.channels.append(channels);
    return info;
}

// JUCE creates each VST2 shell member during discovery. Inspect that
// instance in place instead of opening every plug-in for a second pass.
using Report = std::function<void(const Text&)>;
class Vst2Scanner final : public juce::VSTPluginFormat {
  public:
    Vst2Scanner(juce::AudioPluginFormat& format, Report report) : loader(format), step(std::move(report)) {}
    std::map<int, LayoutInfo> layouts;

  private:
    juce::AudioPluginFormat& loader;
    Report step;
    int index = 0;
    void createPluginInstance(const juce::PluginDescription& desc, double rate, int frames,
                              PluginCreationCallback callback) override {
        if (desc.uniqueId) step(Text(++index) + "  " + desc.name);
        Text why;
        auto plugin = loader.createInstanceFromDescription(desc, rate, frames, why);
        if (plugin) layouts.emplace(desc.uniqueId, inspectLayouts(*plugin, true));
        callback(std::move(plugin), why);
    }
};
std::vector<File> defaultFolders(bool includeVst2) {
    const auto programs = File::getSpecialLocation(File::globalApplicationsDirectory);
    const auto common = File::getSpecialLocation(File::windowsProgramFilesCommon);
    const auto local = File::getSpecialLocation(File::windowsLocalAppData).getChildFile("Programs/Common");
    std::vector<File> paths{common.getChildFile("VST3"), local.getChildFile("VST3")};
    if (!includeVst2) return paths;
    paths.push_back(programs.getChildFile("Steinberg/VSTPlugins"));
    paths.push_back(programs.getChildFile("VSTPlugins"));
    paths.push_back(common.getChildFile("VST2"));
    for (const auto& path : {common.getChildFile("Steinberg/VST2"), common.getChildFile("VSTPlugins"),
                             programs.getChildFile("VST2"), local.getChildFile("VST2")})
        if (path.isDirectory()) paths.push_back(path);
    const auto registered =
        juce::WindowsRegistry::getValue("HKEY_LOCAL_MACHINE\\Software\\VST\\VSTPluginsPath");
    if (File::isAbsolutePath(registered)) {
        const File path(registered);
        if (!path.isRoot() && path.isDirectory() &&
            std::find(paths.begin(), paths.end(), path) == paths.end())
            paths.push_back(path);
    }
    return paths;
}
Value folderNames(const std::vector<File>& folders) {
    auto paths = array();
    for (const auto& folder : folders) paths.append(folder.getFullPathName());
    return paths;
}
bool waitingForInput(DWORD threadId) {
    // Some shells show a folder picker even when launched with SW_HIDE.
    // Inspect only this disposable probe's windows. Never answer for the user.
    bool waiting = false;
    EnumThreadWindows(
        threadId,
        [](HWND window, LPARAM context) -> BOOL {
            wchar_t name[32]{};
            if (IsWindowVisible(window) && GetClassNameW(window, name, 32) && wcscmp(name, L"#32770") == 0 &&
                (GetDlgItem(window, IDOK) || GetDlgItem(window, IDYES))) {
                *reinterpret_cast<bool*>(context) = true;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&waiting));
    return waiting;
}
Value scanChild(const File& module, std::stop_token stop, const Report& report, const char*& failure) {
    failure = "插件扫描失败";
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
    // Only a new class buys more time. Keep the process bounded even if a
    // broken shell never terminates its enumeration.
    using namespace std::chrono;
    const auto start = steady_clock::now();
    auto deadline = start + 30s;
    Text previous;
    int dialogTicks = 0;
    while (WaitForSingleObject(process.hProcess, 100) == WAIT_TIMEOUT) {
        const auto now = steady_clock::now();
        juce::FileInputStream input(temp.getFile());
        if (input.openedOk() && input.getTotalLength() <= 1024) {
            const auto status = input.readEntireStreamAsString();
            if (status.startsWithChar('#') && status != previous) {
                previous = status;
                report(status.substring(1));
                deadline = now + 30s;
                dialogTicks = 0;
            }
        }
        dialogTicks = waitingForInput(process.dwThreadId) ? dialogTicks + 1 : 0;
        if (stop.stop_requested() || dialogTicks >= 10 || now >= deadline || now - start >= 5min) {
            failure = dialogTicks >= 10 ? "插件需要交互，请先在厂商工具中完成设置" : "插件扫描超时";
            TerminateProcess(process.hProcess, ERROR_CANCELLED);
            WaitForSingleObject(process.hProcess, 2000);
            CloseHandle(process.hProcess);
            return {};
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    if (code != 0 || temp.getFile().getSize() > 16 * 1024 * 1024) return {};
    return juce::JSON::parse(temp.getFile());
}
} // namespace

Vst::Vst(std::unique_ptr<juce::AudioPluginInstance> p) : processor(std::move(p)) {
    const auto desc = processor->getPluginDescription();
    fixedPins = desc.pluginFormatName == juce::VSTPluginFormat::getFormatName();
    processor->addListener(this);
    HMODULE image{};
    if (GetModuleHandleExW(0, desc.fileOrIdentifier.toWideCharPointer(), &image))
        module.reset(image, [](void* handle) { FreeLibrary(static_cast<HMODULE>(handle)); });
}
Vst::~Vst() {
    processor->removeListener(this);
    if (prepared) processor->releaseResources();
    processor->setPlayHead(nullptr);
    processor.reset();
    // Older plug-ins (including Sonic Maximizer 4) can leave native callbacks
    // queued even after the instance is gone. Give the message loop a grace
    // period before releasing our extra DLL reference on the control thread.
    if (module) juce::Timer::callAfterDelay(300, [image = std::move(module)] {});
}
juce::Optional<juce::AudioPlayHead::PositionInfo> Vst::getPosition() const {
    // A live insert has no song tempo or loop points. Meters that follow
    // transport need the start of the current block in their own sample rate.
    PositionInfo info;
    info.setTimeInSamples(position);
    info.setTimeInSeconds(double(position) / sampleRate);
    info.setIsPlaying(true);
    return info;
}
bool Vst::readSnapshot(const File& file, juce::MemoryBlock& bytes) const {
    if (!file.existsAsFile() || file.getSize() > maxStateBytes || !file.loadFileAsData(bytes) ||
        !bytes.getSize() || bytes.getSize() > maxStateBytes)
        return false;
    // A JUCE wrapper can silently ignore an invalid envelope. In a shared
    // instance that would expose the previous scene's settings.
    if (fixedPins) {
        const std::string_view data(static_cast<const char*>(bytes.getData()), bytes.getSize());
        return data.size() >= 28 && (data.starts_with("CcnK") || data.starts_with("KncC"));
    }
    auto xml = juce::AudioProcessor::getXmlFromBinary(bytes.getData(), int(bytes.getSize()));
    return xml && xml->hasTagName("VST3PluginState") &&
           (xml->getChildByName("IComponent") || xml->getChildByName("IEditController"));
}
bool Vst::restore(const juce::MemoryBlock& bytes) {
    if (auto* vst = processor->getVSTClient())
        return vst->loadFromFXBFile({static_cast<const std::byte*>(bytes.getData()), bytes.getSize()});
    processor->setStateInformation(bytes.getData(), int(bytes.getSize()));
    return true;
}

bool Vst::prepare(Slot& slot, int rate, int channels, const File& snapshot) {
    if (processor->getBusCount(true) < 1 || processor->getBusCount(false) < 1) return false;
    processor->releaseResources();
    if (snapshot.exists()) {
        juce::MemoryBlock bytes;
        if (!readSnapshot(snapshot, bytes) || !restore(bytes)) {
            slot.error = "插件状态文件无效或无法读取";
            return false;
        }
    }
    if (!configureLayout(*processor, channels, slot.buses, fixedPins)) return false;
    mainChannels = channels;
    for (const auto& bus : slot.buses) {
        if (processor->getChannelCountOfBus(true, bus.index) != bus.channels) return false;
        auxOffsets.push_back(processor->getChannelIndexInProcessBlockBuffer(true, bus.index, 0));
    }
    sampleRate = rate;
    processor->setPlayHead(this);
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
        position += n;
        for (int c = 0; c < mainChannels; ++c) std::copy_n(data[c], n, audio[c].data());
    } catch (...) {
        fault.store(true);
    }
    busy.clear(std::memory_order_release);
}

void Vst::flushParameters() {
    // VST2 writes through immediately. VST3 sends changes to its component
    // at process(). Flush the parameter queue without advancing transport.
    if (fixedPins) return;
    juce::AudioBuffer<float> empty(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), 0);
    midi.clear();
    processor->processBlock(empty, midi);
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
        flushParameters();
        processor->getStateInformation(block);
    } catch (...) {
        fault.store(true);
    }
    busy.clear(std::memory_order_release);
    if (fault.load() || !block.getSize() || block.getSize() > maxStateBytes) return false;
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
    const auto settings = root.getChildFile("vst-paths.json");
    if (settings.exists()) {
        const auto data = juce::JSON::parse(settings);
        // Legacy profiles contain only a list of roots. A cached VST2 or
        // an old path is not an opt-in to loading legacy code.
        const bool structured = data.getDynamicObject() != nullptr;
        useDefaultFolders = structured && !data.hasProperty("folders");
        if (!data.isArray() && !(structured && data["vst2Enabled"].isBool())) invalidFolders = true;
        if (!useDefaultFolders) {
            const auto& paths = data.isArray() ? data : data["folders"];
            if (const auto* list = paths.getArray()) {
                for (const auto& path : *list) {
                    if (path.isString() && File::isAbsolutePath(path.toString()))
                        folders.emplace_back(path.toString());
                    else
                        invalidFolders = true;
                }
            } else
                invalidFolders = true;
        }
        legacyEnabled = !invalidFolders && structured && bool(data["vst2Enabled"]);
    }
    if (useDefaultFolders && !invalidFolders) folders = defaultFolders(legacyEnabled);
    if (!safe) load(juce::JSON::parse(root.getChildFile("catalog.json")));
}
Plugins::~Plugins() {
    worker.request_stop();
    if (worker.joinable()) worker.join();
    closeAll();
}
Value Plugins::probe(const File& module, const File& progressFile) {
    // A short status line cannot be mistaken for a successful JSON catalog.
    // The child atomically replaces it with the final array on success.
    auto nextReport = std::chrono::steady_clock::time_point{};
    auto step = [&](const Text& message) {
        const auto now = std::chrono::steady_clock::now();
        if (progressFile == File{} || now < nextReport) return;
        nextReport = now + std::chrono::milliseconds(400);
        if (!progressFile.replaceWithText("#" + message.substring(0, 120)))
            throw std::runtime_error("Cannot write scan progress");
    };
    auto fmt = formatFor(module);
    if (!fmt) return {};
    juce::OwnedArray<juce::PluginDescription> found;
    std::unique_ptr<Vst2Scanner> vst2;
    if (fmt->getName() == juce::VSTPluginFormat::getFormatName()) {
        vst2 = std::make_unique<Vst2Scanner>(*fmt, step);
        vst2->findAllTypesForFile(found, module.getFullPathName());
    } else {
        fmt->findAllTypesForFile(found, module.getFullPathName());
    }
    Value result = array();
    std::unique_ptr<juce::AudioPluginInstance> keepAlive;
    int index = 0;
    for (auto* desc : found) {
        if (!vst2 && found.size() > 1) step(Text(++index) + "/" + Text(found.size()) + "  " + desc->name);
        if (desc->isInstrument || desc->category == "Synth" || desc->category == "Tone generation" ||
            desc->category == "Shell")
            continue;
        LayoutInfo layout;
        if (vst2) {
            const auto it = vst2->layouts.find(desc->hasSharedContainer ? desc->uniqueId : 0);
            if (it == vst2->layouts.end()) continue;
            layout = it->second;
        } else {
            // Some effects (e.g. BBE Sonic Maximizer) start with disabled
            // buses. A 0/0 description alone cannot identify a generator.
            Text why;
            auto plugin = fmt->createInstanceFromDescription(*desc, clockRate, maxBlock, why);
            if (!plugin) continue;
            desc->numInputChannels = plugin->getTotalNumInputChannels();
            desc->numOutputChannels = plugin->getTotalNumOutputChannels();
            plugin->releaseResources();
            layout = inspectLayouts(*plugin, false);
            // Keep the module loaded between classes of a large shell.
            if (found.size() > 1 && !keepAlive) keepAlive = std::move(plugin);
        }
        if (!layout.channels.size()) continue;
        const bool useProductName = vst2 && !desc->hasSharedContainer && desc->descriptiveName.isNotEmpty();
        auto info = object({{"type", typeOf(*desc)},
                            {"name", useProductName ? desc->descriptiveName : desc->name},
                            {"vendor", desc->manufacturerName},
                            {"category", desc->category},
                            {"format", formatLabel(*desc)},
                            {"layouts", layout.channels},
                            {"buses", layout.buses}});
        result.append(object({{"effect", info}, {"xml", desc->createXml()->toString()}}));
    }
    return result;
}

bool Plugins::allowed(const juce::PluginDescription& desc) const {
    if (!File::isAbsolutePath(desc.fileOrIdentifier)) return false;
    const File file(desc.fileOrIdentifier);
    const bool matches =
        (file.hasFileExtension("vst3") && desc.pluginFormatName == juce::VST3PluginFormat::getFormatName()) ||
        (legacyEnabled && file.hasFileExtension("dll") &&
         desc.pluginFormatName == juce::VSTPluginFormat::getFormatName());
    return matches &&
           std::any_of(folders.begin(), folders.end(), [&](const File& dir) { return file.isAChildOf(dir); });
}

// A saved slot can predate the format field, or outlive the catalog. When
// available, always prefer the type validated against the module description.
bool Plugins::isVst2(const Slot& slot) const {
    return legacyTypes.contains(slot.type) ||
           (slot.vst2 && slot.type.starts_with("vst:") && !descriptions.contains(slot.type));
}

bool Plugins::writeSettings(const std::vector<File>& paths, bool defaults, bool vst2) const {
    auto settings = object({{"vst2Enabled", vst2}});
    if (!defaults) put(settings, "folders", folderNames(paths));
    return root.getChildFile("vst-paths.json").replaceWithText(json(settings));
}

void Plugins::setVst2Enabled(bool enabled) {
    if (enabled == legacyEnabled) return;
    if (scanning()) throw GraphError("请等待插件扫描结束");
    auto next = useDefaultFolders ? defaultFolders(enabled) : folders;
    if (!writeSettings(next, useDefaultFolders, enabled)) throw GraphError("无法保存 VST2 插件设置");
    folders = std::move(next);
    legacyEnabled = enabled;
    skipped = array();
    if (!safe) load(cache);
}

void Plugins::changeFolders(const File& add, int remove) {
    if (scanning()) return error(send, Text::fromUTF8("请等待插件扫描结束"));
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
        next = defaultFolders(legacyEnabled);
    const bool defaults = add == File{} && remove < 0;
    if (!writeSettings(next, defaults, legacyEnabled)) return error(send, Text::fromUTF8("无法保存扫描目录"));
    useDefaultFolders = defaults;
    invalidFolders = false;
    folders = std::move(next);
    skipped = array();
    if (!safe) load(juce::JSON::parse(root.getChildFile("catalog.json")));
    catalog();
}
void Plugins::load(Value data) {
    entries.clear();
    descriptions.clear();
    // A running rack may still refer to a module removed in a later scan.
    // Keep its known format for the rest of the session.
    cache = std::move(data);
    invalidCatalog = !cache.isArray() && root.getChildFile("catalog.json").exists();
    if (const auto* list = cache.getArray())
        for (const auto& item : *list) {
            auto xml = juce::parseXML(item["xml"].toString());
            juce::PluginDescription desc;
            auto effect = item["effect"];
            if (!xml || !desc.loadFromXml(*xml) || !validEffect(effect) ||
                effect["type"].toString() != typeOf(desc)) {
                invalidCatalog = true;
                continue;
            }
            const auto key = str(effect["type"]);
            if (desc.pluginFormatName == juce::VSTPluginFormat::getFormatName()) legacyTypes.insert(key);
            if (!allowed(desc)) continue;
            if (!descriptions.emplace(key, desc).second) continue;
            put(effect, "format", formatLabel(desc));
            entries.add(effect);
        }
}
void Plugins::catalog() {
    if (invalidFolders) {
        error(send, Text::fromUTF8("扫描目录配置损坏，请在全局设置中重新选择"));
        invalidFolders = false;
    }
    if (invalidCatalog) {
        error(send, Text::fromUTF8("插件列表损坏，请在全局设置中重新扫描"));
        invalidCatalog = false;
    }
    send(object({{"type", "catalog"},
                 {"list", Value(entries)},
                 {"vst2Enabled", legacyEnabled},
                 {"scanned", cache.isArray()},
                 {"folders", folderNames(folders)},
                 {"scanning", progress},
                 {"failures", skipped.size()},
                 {"skipped", skipped},
                 {"safe", safe}}));
}

void Plugins::scan() {
    if (safe) {
        error(send, Text::fromUTF8("安全模式已停用第三方插件扫描"));
        return;
    }
    if (scanning() || folders.empty()) return;
    progress = Text::fromUTF8("查找插件…");
    catalog();
    worker = std::jthread([this, includeVst2 = legacyEnabled](std::stop_token stop) {
        std::vector<File> incompatible;
        const auto modules = findModules(folders, includeVst2, stop, &incompatible);
        auto issues = array();
        const auto skip = [&](const File& file, const char* reason) {
            issues.append(object({{"path", file.getFullPathName()}, {"reason", Text::fromUTF8(reason)}}));
        };
        for (const auto& file : incompatible) skip(file, "仅支持 Windows x64 插件");
        Value list = array();
        int index = 0;
        for (const auto& file : modules) {
            if (stop.stop_requested()) return;
            const Text label = Text(++index) + "/" + Text(int(modules.size())) + "  " + file.getFileName();
            const auto report = [&](const Text& detail) {
                std::scoped_lock lock(mutex);
                put(result = object(), "current",
                    detail.isEmpty() ? label : label + Text::fromUTF8("  ·  ") + detail);
            };
            report({});
            const char* failure;
            const Value data = scanChild(file, stop, report, failure);
            if (auto* items = data.getArray()) {
                for (const auto& item : *items) list.append(item);
                if (items->isEmpty()) skip(file, "未找到可用的单声道或立体声效果器");
            } else
                skip(file, failure);
        }
        std::scoped_lock lock(mutex);
        result = object({{"list", list}, {"skipped", issues}});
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
bool Plugins::copyStates(const Id& from, const Id& to, const Graph& graph) {
    std::vector<File> copied;
    for (const auto& n : graph.nodes)
        for (const auto& slot : n.slots) {
            if (!slot.type.starts_with("vst:")) continue;
            const auto source = stateFile(from, slot);
            const auto target = stateFile(to, slot);
            if (target.exists() || (source.exists() && !source.copyFileTo(target))) {
                for (const auto& file : copied) file.deleteFile();
                return false;
            }
            if (source.existsAsFile()) copied.push_back(target);
        }
    return true;
}
std::unique_ptr<Effect> Plugins::create(Slot& slot, int rate, int channels, const Id& scene) {
    if (!slot.type.starts_with("vst:")) return builtin(slot, rate, channels);
    if (safe) {
        slot.error = "安全模式 · 未加载第三方插件";
        return {};
    }
    if (!legacyEnabled && isVst2(slot)) {
        slot.error = "VST2 插件已停用，请在全局设置中启用";
        return {};
    }
    auto it = descriptions.find(slot.type);
    slot.error = "缺失插件";
    if (it == descriptions.end() || !File(it->second.fileOrIdentifier).exists()) return {};
    try {
        Text why;
        auto format = formatFor(File(it->second.fileOrIdentifier));
        auto p = format ? format->createInstanceFromDescription(it->second, rate, maxBlock, why) : nullptr;
        if (!p) {
            slot.error = "缺失插件或加载失败";
            return {};
        }
        auto fx = std::make_unique<Vst>(std::move(p));
        slot.error.clear();
        if (!fx->prepare(slot, rate, channels, scene.empty() ? File{} : stateFile(scene, slot))) {
            if (slot.error.empty()) slot.error = "插件不接受当前声道或侧链布局";
            return {};
        }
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
    fx->markEdited();
    editors[id] = std::make_unique<Editor>(*fx->processor);
    send(object({{"type", "editor"}, {"id", Text(id)}, {"open", true}}));
}
void Plugins::closeEditor(const Id& id) {
    if (editors.erase(id)) send(object({{"type", "editor"}, {"id", Text(id)}, {"open", false}}));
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
        skipped = item["skipped"];
        // A VST3-only scan must not discard previously discovered VST2
        // entries. Keep the metadata dormant without inspecting their files.
        auto list = item["list"];
        if (!legacyEnabled && cache.isArray())
            for (const auto& entry : *cache.getArray())
                if (legacyTypes.contains(str(entry["effect"]["type"]))) list.append(entry);
        load(std::move(list));
        if (!root.getChildFile("catalog.json").replaceWithText(json(cache)))
            error(send, Text::fromUTF8("插件列表无法写入用户目录"));
        catalog();
    } else if (!item["current"].isVoid()) {
        progress = item["current"].toString();
        send(object({{"type", "pluginProgress"}, {"scanning", progress}}));
    }
}
} // namespace kotoa
