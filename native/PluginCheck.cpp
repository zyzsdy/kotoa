// SPDX-License-Identifier: AGPL-3.0-only
#include "Plugins.h"

namespace kotoa {
// Runs in a disposable process. No physical devices or user presets are touched.
Value Plugins::check(const File& module, const File& file, const Text& effectName) {
    const auto scanned = probe(module);
    if (!scanned.isArray() || !scanned.size()) return object({{"error", "no insert effects"}});
    int index = 0;
    if (effectName.isNotEmpty()) {
        while (index < scanned.size() && scanned[index]["effect"]["name"].toString() != effectName) ++index;
        if (index == scanned.size()) return object({{"error", "effect not found"}, {"name", effectName}});
    }
    const auto& item = scanned[index];
    const auto& layouts = item["effect"]["layouts"];
    const int channels = layouts.getArray()->contains(2) ? 2 : 1;
    juce::PluginDescription desc;
    auto xml = juce::parseXML(item["xml"].toString());
    if (!xml || !desc.loadFromXml(*xml)) return object({{"error", "bad description"}});
    auto fmt = formatFor(module);
    if (!fmt) return object({{"error", "unsupported module"}});
    Text why;
    auto instance = fmt->createInstanceFromDescription(desc, 44100, maxBlock, why);
    if (!instance) return object({{"error", why}});
    Vst plugin(std::move(instance));
    Slot slot{"test", str(item["effect"]["type"])};
    std::vector<Auxiliary> aux;
    if (const auto* buses = item["effect"]["buses"].getArray())
        for (auto& bus : *buses) {
            slot.buses.push_back({int(bus["index"]), int(bus["channels"])});
            aux.push_back({int(bus["index"]), int(bus["channels"]), true});
        }
    if (!plugin.prepare(slot, 44100, channels, File())) return object({{"error", "layout refused"}});
    const auto energy = [&](Vst& instance, bool key, bool main) {
        double sum = 0;
        Block block;
        for (int i = 0; i < 240; ++i) {
            const int frames = 220 + (i % 2);
            for (int j = 0; j < frames; ++j) {
                const auto phase = (j + int(i * 220.5)) * 6.283185307 / 44100.;
                block[0][j] = block[1][j] = main ? .03f * float(std::sin(phase * 997)) : 0.f;
                for (auto& bus : aux)
                    bus.buffer[0][j] = bus.buffer[1][j] = key ? .8f * float(std::sin(phase * 211)) : 0.f;
            }
            instance.process(block, frames, aux);
            if (i >= 200)
                for (int j = 0; j < frames; ++j) sum += block[0][j] * block[0][j];
        }
        return std::sqrt(sum / 8820);
    };
    Value names = array();
    for (auto* parameter : plugin.processor->getParameters()) {
        // Some compressors come up in internal-key mode. Change the disposable
        // test instance only; actual sessions always honour the user's state.
        if (parameter->getName(128) == "Side Chain Input" ||
            parameter->getName(128) == "Side Chain Expert Mode") {
            parameter->setValueNotifyingHost(1.f);
            names.append(parameter->getName(128) + "=" + parameter->getCurrentValueAsText());
        }
    }
    juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
    const auto low = energy(plugin, false, true), high = energy(plugin, true, true),
               leak = energy(plugin, true, false);
    bool editor = false;
    if (plugin.processor->hasEditor()) {
        std::unique_ptr<juce::AudioProcessorEditor> ui(plugin.processor->createEditorAndMakeActive());
        editor = ui != nullptr && ui->getWidth() > 0;
    }
    const bool saved = plugin.snapshot(file);
    auto second = fmt->createInstanceFromDescription(desc, 44100, maxBlock, why);
    bool restored = false;
    double restoredKey = 0;
    if (second && saved) {
        Vst clone(std::move(second));
        restored = clone.prepare(slot, 44100, channels, file);
        if (restored) {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
            energy(clone, false, true);
            restoredKey = energy(clone, true, true);
            restored = !clone.failed() && std::abs(restoredKey - high) < std::max(1.e-6, high * .02);
        }
    }
    return object({{"effect", item["effect"]},
                   {"channels", channels},
                   {"parameters", names},
                   {"dryKeyRms", low},
                   {"loudKeyRms", high},
                   {"keyLeakRms", leak},
                   {"failed", plugin.failed()},
                   {"latency", plugin.latency()},
                   {"editor", editor},
                   {"stateBytes", file.getSize()},
                   {"restoredKeyRms", restoredKey},
                   {"restored", restored}});
}
} // namespace kotoa
