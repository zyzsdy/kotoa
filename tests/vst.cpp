// SPDX-License-Identifier: AGPL-3.0-only
#include "Plugins.h"
#include <iostream>

int wmain(int argc, wchar_t** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 2) return 2;
    bool sidechain = false;
    juce::String effectName;
    for (int i = 2; i < argc; ++i) {
        if (juce::String(argv[i]) == "--effect" && i + 1 < argc)
            effectName = argv[++i];
        else if (juce::String(argv[i]) == "--sidechain")
            sidechain = true;
        else
            return 2;
    }
    juce::TemporaryFile scratch(".bin");
    const auto result = kotoa::Plugins::check(juce::File(argv[1]), scratch.getFile(), effectName);
    std::cout << kotoa::json(result) << "\n";
    if (result.hasProperty("error") || bool(result["failed"]) || double(result["dryKeyRms"]) < 1.e-7 ||
        double(result["keyLeakRms"]) > 1.e-4 || !bool(result["restored"]))
        return 1;
    if (sidechain && double(result["loudKeyRms"]) >= .9 * double(result["dryKeyRms"])) return 3;
}
