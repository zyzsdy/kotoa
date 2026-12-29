// SPDX-License-Identifier: AGPL-3.0-only
#include "Plugins.h"
#include <windows.h>
#include <iostream>

using namespace kotoa;
namespace {
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #condition);    \
    } while (false)

void checkGain(Effect& fx, float gain) {
    Block samples{};
    for (const int frames : {220, 221, 240, maxBlock}) {
        samples[0].fill(.5f);
        samples[1].fill(-.25f);
        fx.process(samples, frames, {});
        CHECK(!fx.failed());
        CHECK(samples[0][frames - 1] == .5f * gain);
        CHECK(samples[1][frames - 1] == -.25f * gain);
        if (frames < maxBlock) CHECK(samples[0][frames] == .5f);
    }
}

void checkDeferredUnload(const File& file) {
    const auto path = file.getFullPathName();
    const auto loaded = [&] { return GetModuleHandleW(path.toWideCharPointer()) != nullptr; };
    CHECK(loaded());
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (loaded() && std::chrono::steady_clock::now() < until)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    CHECK(!loaded());
}

void scan(Plugins& host, const Value& catalog) {
    host.scan();
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (catalog["scanning"].toString().isNotEmpty() && std::chrono::steady_clock::now() < until) {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        host.poll(nullptr, "");
    }
    CHECK(catalog["scanning"].toString().isEmpty());
}

void checkFactoryDiscovery(const File& file) {
    // Loading an instrument just to query its bus count can open a sample
    // library dialog and block the other effects in the same factory.
    juce::DynamicLibrary module(file.getFullPathName());
    const auto count = reinterpret_cast<int (*)()>(module.getFunction("instanceCount"));
    CHECK(count && count() == 0);
    juce::OwnedArray<juce::PluginDescription> classes;
    juce::VST3PluginFormat format;
    format.findAllTypesForFile(classes, file.getFullPathName());
    CHECK(classes.size() == 1 && classes[0]->numInputChannels == 0 && classes[0]->numOutputChannels == 0);
    CHECK(count() == 0);
    CHECK(Plugins::probe(file).size() == 1 && count() > 0);
}

void run(const File& root, const File& fixture, const File& shell, const File& modern) {
    const auto folder = root.getChildFile("音声 effects");
    CHECK(folder.createDirectory().wasOk());
    const auto dll = folder.getChildFile("gain x64.DLL");
    CHECK(fixture.copyFileTo(dll));
    CHECK(folder.getChildFile("truncated.dll").replaceWithText("MZ"));
    const auto bundle = folder.getChildFile("bundle.vst3");
    CHECK(bundle.createDirectory().wasOk());
    CHECK(fixture.copyFileTo(bundle.getChildFile("private.dll")));
    auto files = Plugins::findModules({folder, folder});
    CHECK(files.size() == 2 && std::count(files.begin(), files.end(), dll) == 1);
    CHECK(bundle.deleteRecursively());

    // An ordinary helper DLL and a different CPU architecture must never
    // reach the loader. Derive both local test files from our own fixture.
    juce::MemoryBlock bytes;
    CHECK(fixture.loadFileAsData(bytes));
    const auto other = folder.getChildFile("other CPU.dll");
    auto* data = static_cast<char*>(bytes.getData());
    auto* header =
        reinterpret_cast<IMAGE_NT_HEADERS64*>(data + reinterpret_cast<IMAGE_DOS_HEADER*>(data)->e_lfanew);
    header->FileHeader.Machine = IMAGE_FILE_MACHINE_ARM64;
    CHECK(other.replaceWithData(data, bytes.getSize()));
    header->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    const auto start = std::string_view(data, bytes.getSize()).find("VSTPluginMain");
    CHECK(start != std::string_view::npos);
    data[start] = 'X';
    CHECK(folder.getChildFile("helper.dll").replaceWithData(data, bytes.getSize()));
    std::vector<File> incompatible;
    CHECK(Plugins::findModules({folder}, {}, &incompatible) == std::vector<File>{dll});
    CHECK(incompatible == std::vector<File>{other});
    std::stop_source cancelled;
    cancelled.request_stop();
    CHECK(Plugins::findModules({folder}, cancelled.get_token()).empty());

    auto paths = array();
    paths.append(folder.getFullPathName());
    CHECK(root.getChildFile("vst-paths.json").replaceWithText(json(paths)));
    Value catalog, errorMessage;
    auto collect = [&](const Value& m) {
        if (m["type"] == "catalog") catalog = m;
        if (m["type"] == "error") errorMessage = m["error"];
    };
    Slot slot{"test", ""};
    Slot newer{"test", ""};
    const auto vst3 = folder.getChildFile("test.vst3");
    {
        Plugins host(root, collect);
        scan(host, catalog);
        CHECK(errorMessage.isVoid());
        CHECK(catalog["list"].size() == 1 && int(catalog["failures"]) == 1);
        CHECK(catalog["skipped"][0]["path"].toString() == other.getFullPathName());
        const auto& entry = catalog["list"][0];
        CHECK(entry["name"] == "Test Gain" && entry["vendor"] == "Kotoa");
        CHECK(entry["format"] == "VST2" && entry["layouts"].size() == 1 && int(entry["layouts"][0]) == 2 &&
              !entry["buses"].size());
        slot.type = str(entry["type"]);
        CHECK(slot.type.starts_with("vst:"));
        auto differentlyCased = Plugins::probe(folder.getChildFile("GAIN X64.dll"));
        CHECK(differentlyCased.size() == 1 && str(differentlyCased[0]["effect"]["type"]) == slot.type);
        Node mixer{"mix"};
        mixer.slots.push_back(slot);
        Plan plan({{mixer}, {}}, {},
                  [&](Slot& s, int rate, int channels) { return host.create(s, rate, channels, "scene"); });
        auto* plugin = dynamic_cast<Vst*>(plan.plugin(slot.id).effect.get());
        CHECK(plugin);
        checkGain(*plugin, .5f);
        plugin->processor->getParameters()[0]->setValueNotifyingHost(.25f);
        checkGain(*plugin, .25f);
        CHECK(host.save(&plan, "scene"));
        host.copyStates("scene", "copy", plan.config());
        host.deleteStates("scene", plan.config());
    }
    {
        Plugins host(root, collect);
        host.catalog();
        CHECK(str(catalog["list"][0]["type"]) == slot.type);
        auto restored = host.create(slot, 44100, 2, "copy");
        CHECK(restored && slot.error.empty());
        checkGain(*restored, .25f);
        auto initial = host.create(slot, 48000, 2, "scene");
        CHECK(initial);
        checkGain(*initial, .5f);
        CHECK(!host.create(slot, 48000, 1, "scene") && slot.error == "插件不接受当前声道或侧链布局");
        host.changeFolders({}, 0);
        CHECK(catalog["list"].size() == 0);
        CHECK(!host.create(slot, 48000, 2, "scene") && slot.error == "缺失插件");
        host.changeFolders(folder);
        CHECK(catalog["list"].size() == 1);
        CHECK(modern.copyFileTo(vst3));
        checkFactoryDiscovery(vst3);
        scan(host, catalog);
        CHECK(catalog["list"].size() == 2);
        for (const auto& item : *catalog["list"].getArray()) {
            CHECK(item["name"] == "Test Gain" && item["vendor"] == "Kotoa");
            if (item["format"] == "VST3") {
                CHECK(item["layouts"].size() == 2);
                newer.type = str(item["type"]);
            }
        }
        CHECK(!newer.type.empty() && newer.type != slot.type);
        auto stereo = host.create(newer, 48000, 2, "copy");
        CHECK(stereo);
        checkGain(*stereo, .75f);
        auto mono = host.create(newer, 44100, 1, "copy");
        CHECK(mono);
    }
    checkDeferredUnload(vst3);
    // The original VST3-only catalog didn't store UI format / layout hints.
    const auto catalogFile = root.getChildFile("catalog.json");
    auto legacy = juce::JSON::parse(catalogFile);
    CHECK(legacy.size() == 2);
    for (auto& item : *legacy.getArray())
        if (item["effect"]["format"] == "VST3") {
            item["effect"].getDynamicObject()->removeProperty("format");
            item["effect"].getDynamicObject()->removeProperty("layouts");
        }
    CHECK(catalogFile.replaceWithText(json(legacy)));
    {
        Plugins host(root, collect);
        host.catalog();
        CHECK(catalog["list"].size() == 2);
        for (const auto& item : *catalog["list"].getArray())
            if (str(item["type"]) == newer.type) CHECK(item["format"] == "VST3");
        auto existing = host.create(slot, 44100, 2, "copy");
        CHECK(existing);
        checkGain(*existing, .25f);
        const auto files = root.getChildFile("States").findChildFiles(File::findFiles, false, "*.bin");
        CHECK(files.size() == 1 && files[0].deleteFile() && files[0].create().wasOk());
        CHECK(!host.create(slot, 44100, 2, "copy") && slot.error == "插件状态文件无效或无法读取");
        CHECK(vst3.deleteFile());
        CHECK(!host.create(newer, 48000, 2, "copy") && newer.error == "缺失插件");
    }
    {
        Plugins safe(root, collect, true);
        safe.catalog();
        CHECK(bool(catalog["safe"]) && !catalog["list"].size());
        CHECK(!safe.create(slot, 44100, 2, "copy") && slot.error.starts_with("安全模式"));
        safe.scan();
        CHECK(!errorMessage.isVoid());
    }
    checkDeferredUnload(dll);
    CHECK(dll.deleteFile());
    Plugins host(root, collect);
    CHECK(!host.create(slot, 44100, 2, "copy") && slot.error == "缺失插件");

    // A shell must instantiate the selected member, not a second copy of
    // the shell or the first effect with a different display name.
    const auto shellFile = folder.getChildFile("test shell.dll");
    CHECK(shell.copyFileTo(shellFile));
    errorMessage = Value{};
    scan(host, catalog);
    CHECK(errorMessage.isVoid() && catalog["list"].size() == 2);
    CHECK(catalog["list"][0]["type"] != catalog["list"][1]["type"]);
    for (int i : {1, 0}) {
        const auto& entry = catalog["list"][i];
        CHECK(entry["name"] == (i == 0 ? "Gain A" : "Gain B"));
        Slot member{"shell", str(entry["type"])};
        auto effect = host.create(member, 48000, 2, "shell scene");
        CHECK(effect);
        checkGain(*effect, i == 0 ? .25f : .75f);
    }
    checkDeferredUnload(shellFile);
    auto broken = juce::JSON::parse(catalogFile);
    CHECK(broken.size() == 2);
    broken[0]["effect"].getDynamicObject()->removeProperty("vendor");
    CHECK(catalogFile.replaceWithText(json(broken)));
    Plugins partial(root, collect);
    partial.catalog();
    CHECK(!errorMessage.isVoid() && catalog["list"].size() == 1);
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc == 4 && Text(argv[1]) == "--probe") {
        const File output(argv[3]);
        if (output.exists() || output.getParentDirectory() != File::getSpecialLocation(File::tempDirectory) ||
            !output.hasFileExtension("json"))
            return 2;
        return output.replaceWithText(json(Plugins::probe(File(argv[2]), output))) ? 0 : 3;
    }
    if (argc != 4) return 2;
    const auto root =
        File::getSpecialLocation(File::tempDirectory).getChildFile("Kotoa test " + juce::Uuid().toString());
    try {
        run(root, File(argv[1]), File(argv[2]), File(argv[3]));
        CHECK(root.deleteRecursively());
        std::cout << "VST2 + VST3 scan, shell, processing and scene state passed\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        root.deleteRecursively();
        return 1;
    }
}
