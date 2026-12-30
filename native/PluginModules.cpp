// SPDX-License-Identifier: AGPL-3.0-only
#include "Plugins.h"
#include <windows.h>
#include <array>
#include <cstring>

namespace kotoa {
namespace {
enum class Dll { other, incompatible, vst2 };

// VST2 shares .dll with ordinary libraries. Read the PE export table as data
// so that scanning a plug-in folder never runs every dependency's DllMain.
Dll inspectDll(const File& file) {
    juce::FileInputStream input(file);
    const auto length = input.getTotalLength();
    const auto read = [&](juce::int64 offset, auto& value) {
        constexpr int bytes = sizeof(value);
        return offset >= 0 && offset <= length - bytes && input.setPosition(offset) &&
               input.read(&value, bytes) == bytes;
    };
    IMAGE_DOS_HEADER dos{};
    DWORD signature{};
    IMAGE_FILE_HEADER header{};
    if (!input.openedOk() || !read(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        !read(dos.e_lfanew, signature) || signature != IMAGE_NT_SIGNATURE ||
        !read(juce::int64(dos.e_lfanew) + 4, header) || !(header.Characteristics & IMAGE_FILE_DLL) ||
        !header.NumberOfSections || header.NumberOfSections > 96)
        return Dll::other;
    const auto optional = juce::int64(dos.e_lfanew) + 4 + sizeof(header);
    WORD magic{};
    if (!read(optional, magic) ||
        (magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC && magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC))
        return Dll::other;
    const bool pe64 = magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    const auto directories = pe64 ? offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory)
                                  : offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory);
    IMAGE_DATA_DIRECTORY exports{};
    if (header.SizeOfOptionalHeader < directories + sizeof(exports) ||
        !read(optional + directories, exports) || !exports.VirtualAddress)
        return Dll::other;

    std::array<IMAGE_SECTION_HEADER, 96> sections;
    for (int i = 0; i < header.NumberOfSections; ++i)
        if (!read(optional + header.SizeOfOptionalHeader + i * sizeof(sections[0]), sections[i]))
            return Dll::other;
    const auto fromRva = [&](juce::int64 address, auto& value) {
        for (int i = 0; i < header.NumberOfSections; ++i) {
            const auto& section = sections[i];
            const auto delta = address - section.VirtualAddress;
            if (delta >= 0 && delta + sizeof(value) <= section.SizeOfRawData)
                return read(juce::int64(section.PointerToRawData) + delta, value);
        }
        return false;
    };
    IMAGE_EXPORT_DIRECTORY table{};
    if (!fromRva(exports.VirtualAddress, table) || !table.AddressOfNames) return Dll::other;
    // PE export names are sorted. JUCE also accepts the older "main" entry point.
    const auto hasExport = [&](const auto& target) {
        DWORD low = 0, high = table.NumberOfNames;
        while (low < high) {
            const DWORD mid = low + (high - low) / 2;
            DWORD address{};
            char name[sizeof(target)];
            if (!fromRva(table.AddressOfNames + juce::int64(mid) * sizeof(DWORD), address) ||
                !fromRva(address, name))
                return false;
            const int diff = std::strncmp(name, target, sizeof(name));
            if (diff == 0) return true;
            if (diff < 0)
                low = mid + 1;
            else
                high = mid;
        }
        return false;
    };
    if (!hasExport("VSTPluginMain") && !hasExport("main")) return Dll::other;
    return pe64 && header.Machine == IMAGE_FILE_MACHINE_AMD64 ? Dll::vst2 : Dll::incompatible;
}

void discover(const File& folder, std::vector<File>& list, bool includeVst2, std::stop_token stop,
              int depth = 0) {
    if (depth > 12 || stop.stop_requested()) return;
    for (const auto& file :
         juce::RangedDirectoryIterator(folder, false, "*", File::findFilesAndDirectories)) {
        if (stop.stop_requested()) return;
        const auto child = file.getFile();
        if (child.isSymbolicLink()) continue;
        if (child.hasFileExtension("vst3"))
            list.push_back(child);
        else if (file.isDirectory())
            discover(child, list, includeVst2, stop, depth + 1);
        else if (includeVst2 && child.hasFileExtension("dll"))
            list.push_back(child);
    }
}
} // namespace

std::vector<File> Plugins::findModules(const std::vector<File>& roots, bool includeVst2, std::stop_token stop,
                                       std::vector<File>* incompatible) {
    std::vector<File> modules;
    for (const auto& dir : roots) discover(dir, modules, includeVst2, stop);
    std::sort(modules.begin(), modules.end());
    modules.erase(std::unique(modules.begin(), modules.end()), modules.end());
    std::erase_if(modules, [&](const File& file) {
        if (stop.stop_requested()) return true;
        if (!file.hasFileExtension("dll")) return false;
        const auto kind = inspectDll(file);
        if (kind == Dll::incompatible && incompatible) incompatible->push_back(file);
        return kind != Dll::vst2;
    });
    return modules;
}

std::unique_ptr<juce::AudioPluginFormat> Plugins::formatFor(const File& module) {
    if (module.hasFileExtension("vst3")) return std::make_unique<juce::VST3PluginFormat>();
    if (module.hasFileExtension("dll") && inspectDll(module) == Dll::vst2)
        return std::make_unique<juce::VSTPluginFormat>();
    return {};
}
} // namespace kotoa
