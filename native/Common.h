// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Graph.h"
#include <functional>
#include <thread>
#include <map>

namespace kotoa {
using Value = juce::var;
using Text = juce::String;
using File = juce::File;
using Send = std::function<void(const Value&)>;
inline Value object(std::initializer_list<std::pair<juce::Identifier, Value>> values = {}) {
    auto* result = new juce::DynamicObject();
    for (const auto& [key, value] : values) result->setProperty(key, value);
    return Value(result);
}
inline Value array() {
    return Value(juce::Array<Value>{});
}
inline Text json(const Value& v) {
    return juce::JSON::toString(v, true);
}
inline Id str(const Value& v) {
    return v.toString().toStdString();
}
inline File dataFolder() {
    auto root = File(juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {})).getChildFile("Kotoa");
    root.createDirectory();
    return root;
}
inline void put(Value& obj, const juce::Identifier& id, const Value& value) {
    obj.getDynamicObject()->setProperty(id, value);
}
inline void error(const Send& send, const Text& text) {
    send(object({{"type", "error"}, {"error", text}}));
}
} // namespace kotoa
