// SPDX-License-Identifier: AGPL-3.0-only
#include "Plugins.h"
#include <windows.h>
#include <shellapi.h>

namespace kotoa {
int runDesktop(HINSTANCE instance, bool smoke, bool safe);
}

namespace {
// JUCE may return an 8.3 spelling of TEMP while PowerShell uses its long name.
juce::String longFolder(const juce::File& folder) {
    const auto name = folder.getFullPathName();
    const auto size = GetLongPathNameW(name.toWideCharPointer(), nullptr, 0);
    if (!size) return {};
    std::wstring value(size, 0);
    const auto length = GetLongPathNameW(name.toWideCharPointer(), value.data(), size);
    if (!length || length >= size) return {};
    return juce::String(value.c_str());
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    juce::ScopedJuceInitialiser_GUI gui;
    int count = 0;
    auto** argv = CommandLineToArgvW(GetCommandLineW(), &count);
    const auto args = juce::StringArray(argv, count);
    LocalFree(argv);
    if (count == 4 && args[1] == "--probe") {
        try {
            const juce::File output(args[3]);
            const auto temp = longFolder(juce::File::getSpecialLocation(juce::File::tempDirectory));
            if (temp.isEmpty() || !temp.equalsIgnoreCase(longFolder(output.getParentDirectory())) ||
                output.exists() || !output.hasFileExtension("json"))
                return 4;
            const auto value = kotoa::Plugins::probe(juce::File(args[2]), output);
            return output.replaceWithText(kotoa::json(value)) ? 0 : 3;
        } catch (...) {
            return 2;
        }
    }
    const bool smoke = count == 2 && args[1] == "--smoke-test";
    juce::InterProcessLock lock(smoke ? "Kotoa.SelfTest" : "Kotoa.Desktop");
    if (!lock.enter(0)) {
        if (auto window = FindWindowW(L"KotoaWorkspace", nullptr)) {
            ShowWindow(window, SW_RESTORE);
            SetForegroundWindow(window);
        }
        return 0;
    }
    const auto result = kotoa::runDesktop(instance, smoke, count == 2 && args[1] == "--safe-mode");
    lock.exit();
    return result;
}
