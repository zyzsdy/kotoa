// SPDX-License-Identifier: AGPL-3.0-only
#include "Profile.h"
#include <windows.h>

namespace kotoa {
namespace {
bool containsScenes(const Value& data) {
    if (!data.isObject() || !data["kotoa.scenes.v1"].isString()) return false;
    const auto scenes = juce::JSON::parse(data["kotoa.scenes.v1"].toString());
    return scenes.isArray();
}
bool known(const File& dir) {
    // A file named import.json by itself may belong to a different app.
    const auto seed = dir.getChildFile("import.json");
    if (seed.existsAsFile()) return containsScenes(juce::JSON::parse(seed));
    return dir.getChildFile("WebView/EBWebView").isDirectory();
}
bool writable(const File& dir) {
    const auto probe = dir.getChildFile("." + juce::Uuid().toString() + ".tmp");
    HANDLE h = CreateFileW(probe.getFullPathName().toWideCharPointer(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}
} // namespace
Profile::Profile(File folder) : base(folder), current(folder) {
    base.createDirectory();
    if (!pointer().existsAsFile()) return;
    const auto data = juce::JSON::parse(pointer());
    const Text path = data["directory"].toString();
    if (File::isAbsolutePath(path) && !path.startsWith("\\\\")) {
        const File target(path);
        if (target == base || (known(target) && writable(target))) {
            current = target;
            return;
        }
    }
    fallback = true;
}

Profile::Choice Profile::choose(const File& dir) {
    selected = {};
    if (!dir.isDirectory() || dir.isRoot() || dir.getFullPathName().startsWith("\\\\") ||
        dir.isAChildOf(current.getChildFile("WebView")) || dir.isAChildOf(current.getChildFile("States")) ||
        !writable(dir))
        return Choice::invalid;
    if (dir == current && !fallback) return Choice::same;
    if (dir == base || known(dir)) {
        selected = dir;
        return Choice::existing;
    }
    if (dir.getNumberOfChildFiles(File::findFilesAndDirectories)) return Choice::invalid;
    selected = dir;
    return Choice::migrate;
}

bool Profile::activate(const Value& exported, Choice expected) {
    if (selected == File{}) return false;
    const auto dir = selected;
    const auto choice = choose(dir);
    if (choice != expected) return false;
    if (choice == Choice::migrate) {
        if (!containsScenes(exported)) return false;
        // Only copy Kotoa data. Never copy the active browser profile, locks
        // or caches. Import app storage once into a clean WebView at startup.
        auto copy = [&](const File& file, const File& target) {
            return !file.isSymbolicLink() && CopyFileW(file.getFullPathName().toWideCharPointer(),
                                                       target.getFullPathName().toWideCharPointer(), TRUE);
        };
        for (auto name : {"vst-paths.json", "catalog.json", "connections.json"}) {
            const auto src = current.getChildFile(name);
            if (src.existsAsFile() && !copy(src, dir.getChildFile(name))) return false;
        }
        const auto states = current.getChildFile("States");
        if (states.isDirectory()) {
            const auto next = dir.getChildFile("States");
            if (next.createDirectory().failed()) return false;
            for (const auto& bin : states.findChildFiles(File::findFiles, false, "*.bin"))
                if (!copy(bin, next.getChildFile(bin.getFileName()))) return false;
        }
        if (!dir.getChildFile("import.json").replaceWithText(json(exported))) return false;
    } else if (choice != Choice::existing)
        return false;
    return pointer().replaceWithText(json(object({{"directory", dir.getFullPathName()}})));
}
} // namespace kotoa
