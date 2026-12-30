// SPDX-License-Identifier: AGPL-3.0-only
#include "Racks.h"

namespace kotoa {
namespace {
constexpr float ignored = -1.f;
constexpr auto stateError = "无法读取插件参数，已保留原场景";
constexpr auto recallError = "无法恢复插件参数，已保留原场景";

bool valuesMatch(const Vst& fx, const std::vector<float>& values) {
    const auto& parameters = fx.processor->getParameters();
    if (parameters.size() != int(values.size())) return false;
    for (int i = 0; i < parameters.size(); ++i)
        if (values[i] != ignored && parameters[i]->getValue() != values[i]) return false;
    return true;
}
} // namespace

Racks::Settings Racks::Instance::share(Settings preset) {
    // Copies of a scene often have identical (and potentially large) chunks.
    // Only live bindings, the factory and the current state own these bytes.
    if (current && current->bytes == preset->bytes && (!preset->decoded || current->values == preset->values))
        return current;
    std::erase_if(presets, [](const auto& p) { return p.expired(); });
    for (const auto& entry : presets)
        if (auto known = entry.lock();
            known && known->bytes == preset->bytes && (!preset->decoded || known->values == preset->values))
            return known;
    if (preset->decoded) presets.emplace_back(preset);
    return preset;
}

Racks::Settings Racks::read(Instance& instance) {
    auto& processor = *static_cast<Vst&>(*instance.effect).processor;
    auto preset = std::make_shared<Preset>();
    try {
        processor.getStateInformation(preset->bytes);
        if (!preset->bytes.getSize() || preset->bytes.getSize() > Vst::maxStateBytes)
            throw GraphError(stateError);
        const auto& parameters = processor.getParameters();
        preset->values.reserve(parameters.size());
        for (auto* p : parameters) {
            // VST3 can include read-only meters in the parameter list. Leave
            // non-automatable values to the vendor's state implementation.
            const auto value = p->getValue();
            const bool writable = !processor.getVST3Client() || p->isAutomatable();
            preset->values.push_back(writable && value >= 0.f && value <= 1.f ? value : ignored);
        }
        preset->decoded = true;
    } catch (...) {
        throw GraphError(stateError);
    }
    return instance.share(std::move(preset));
}

std::shared_ptr<Racks::Instance> Racks::acquire(Slot& slot, const Format& format,
                                                const std::set<Instance*>& used) {
    if (plugins.isVst2(slot) && !plugins.vst2Enabled()) {
        slot.error = "VST2 插件已停用，请在全局设置中启用";
        return {};
    }
    auto& group = pool[format];
    std::erase_if(group, [](const auto& entry) { return entry.expired(); });
    for (auto& entry : group)
        if (auto instance = entry.lock();
            instance && !used.contains(instance.get()) && !instance->effect->failed())
            return instance;

    auto instance = std::make_shared<Instance>();
    // Never adopt the first scene's saved state as the plug-in's default.
    instance->effect = plugins.create(slot, format.rate, format.channels, {});
    if (!instance->effect) return {};
    if (dynamic_cast<Vst*>(instance->effect.get())) {
        try {
            instance->current = instance->initial = read(*instance);
            static_cast<Vst&>(*instance->effect).captured();
        } catch (const GraphError&) {
            slot.error = "无法读取插件初始状态";
            return {};
        }
    }
    group.emplace_back(instance);
    return instance;
}

Racks::Rack Racks::prepare(const Id& id, const Graph& graph, const Rack& previous, bool force) {
    for (auto& [_, entries] : pool) std::erase_if(entries, [](const auto& weak) { return weak.expired(); });
    std::erase_if(pool, [](const auto& group) { return group.second.empty(); });
    Rack result;
    std::set<Instance*> used;
    // Reserve existing assignments before distributing free instances. An
    // insertion before an identical effect must not steal the latter's DSP.
    for (const auto& node : graph.nodes) {
        validateNode(node);
        for (const auto& slot : node.slots) {
            auto [it, added] = result.try_emplace(slot.id);
            if (!added) throw GraphError("重复插件实例", {node.id});
            auto old = previous.find(slot.id);
            if (old == previous.end()) continue;
            const auto& binding = old->second;
            if (binding->format != Format{slot.type, node.rate, node.channels, slot.buses}) continue;
            if (binding->vst2 && !plugins.vst2Enabled() && binding->instance) continue;
            if (!binding->instance && binding->vst2 != plugins.isVst2(slot)) continue;
            if (force && (!binding->instance || binding->instance->effect->failed())) continue;
            it->second = binding;
            if (binding->instance) used.insert(binding->instance.get());
        }
    }
    for (const auto& node : graph.nodes)
        for (const auto& slot : node.slots) {
            auto& binding = result.at(slot.id);
            if (!binding) binding = makeBinding(id, slot, node.rate, node.channels, used);
        }
    return result;
}

std::shared_ptr<Racks::Binding> Racks::makeBinding(const Id& id, Slot slot, int rate, int channels,
                                                   std::set<Instance*>& used) {
    auto binding = std::make_shared<Binding>();
    binding->format = {slot.type, rate, channels, slot.buses};
    binding->vst2 = plugins.isVst2(slot);
    auto& instance = binding->instance;
    instance = acquire(slot, binding->format, used);
    binding->error = slot.error;
    if (!instance) return binding;
    if (instance->initial) {
        binding->file = plugins.stateFile(id, slot);
        binding->preset = instance->initial;
        if (binding->file.exists()) {
            auto preset = std::make_shared<Preset>();
            if (!static_cast<Vst&>(*instance->effect).readSnapshot(binding->file, preset->bytes)) {
                binding->error = "插件状态文件无效或无法读取";
                instance.reset();
                return binding;
            }
            binding->stored = true;
            binding->preset = instance->share(std::move(preset));
        }
    }
    used.insert(instance.get());
    return binding;
}

Racks::Rack Racks::vst2Bindings(const Rack& rack) {
    Rack result;
    for (const auto& [id, binding] : rack)
        if (binding->vst2) result.emplace(id, binding);
    return result;
}

bool Racks::refreshVst2(const Id& id, Rack& rack) {
    std::set<Instance*> used;
    auto changed = vst2Bindings(rack);
    for (auto& [key, binding] : changed) {
        const auto& format = binding->format;
        Slot slot{key, format.type, false, format.buses};
        slot.vst2 = true;
        binding = makeBinding(id, std::move(slot), format.rate, format.channels, used);
        rack.at(key) = binding;
    }
    // The toggle only prepares newly enabled VST2 processors. Never recall
    // a dormant VST3 preset onto a processor rendering the current scene.
    recall(changed);
    return !changed.empty();
}

void Racks::trim(const std::map<Id, Rack>& scenes, const Id& active) {
    // Two scenes can remove opposite copies of the same effect. Preserve
    // the live rack and pack dormant bindings into the remaining instances.
    std::map<Format, std::vector<std::shared_ptr<Instance>>> kept;
    const auto include = [&](const Rack& rack) {
        std::set<Instance*> used;
        std::vector<Binding*> unassigned;
        for (const auto& [_, binding] : rack) {
            if (!binding->instance || binding->instance->effect->failed()) continue;
            const auto& group = kept[binding->format];
            if (std::find(group.begin(), group.end(), binding->instance) != group.end())
                used.insert(binding->instance.get());
            else
                unassigned.push_back(binding.get());
        }
        for (auto* binding : unassigned) {
            auto& group = kept.at(binding->format);
            auto free = std::find_if(group.begin(), group.end(),
                                     [&](const auto& fx) { return !used.contains(fx.get()); });
            if (free == group.end())
                group.push_back(binding->instance);
            else {
                binding->instance = *free;
                if (binding->preset) binding->preset = (*free)->share(binding->preset);
            }
            used.insert(binding->instance.get());
        }
    };
    include(scenes.at(active));
    for (const auto& [id, rack] : scenes)
        if (id != active) include(rack);
}

std::shared_ptr<Effect> Racks::bind(const Rack& rack, Slot& slot) {
    const auto& binding = *rack.at(slot.id);
    slot.error = binding.error;
    return binding.instance ? binding.instance->effect : nullptr;
}

bool Racks::matches(const Rack& rack, const Plan& plan) {
    for (const auto& node : plan.config().nodes)
        for (const auto& slot : node.slots) {
            const auto& binding = *rack.at(slot.id);
            const auto& fx = plan.plugin(slot.id);
            if (slot.error != binding.error ||
                fx.effect != (binding.instance ? binding.instance->effect : nullptr) ||
                (fx.effect && fx.effect->latency() != fx.alignDry.frames()))
                return false;
        }
    return true;
}

void Racks::capture(const Rack& rack) {
    for (const auto& [_, binding] : rack) {
        if (!binding->instance || !binding->preset || binding->instance->effect->failed()) continue;
        auto& instance = *binding->instance;
        auto& fx = static_cast<Vst&>(*instance.effect);
        // No editor, state notification or changed parameter since recall:
        // don't ask the vendor to serialize an entire preset on every switch.
        if (fx.needsSnapshot() || !instance.current || !valuesMatch(fx, instance.current->values)) {
            fx.flushParameters();
            instance.current = read(instance);
            fx.captured();
            // Closing an editor may already have persisted an intermediate
            // value. Returning to the original preset still needs a write.
            binding->dirty = true;
        }
        if (!binding->stored || binding->preset != instance.current) {
            binding->preset = instance.current;
            binding->dirty = true;
        }
    }
}

void Racks::apply(Binding& binding) {
    auto& instance = *binding.instance;
    const auto& preset = binding.preset;
    if (instance.current == preset) return;
    if (!preset->decoded && instance.current && instance.current->bytes == preset->bytes) {
        binding.preset = instance.current;
        return;
    }
    auto& fx = static_cast<Vst&>(*instance.effect);
    auto& processor = *fx.processor;
    // Invalidate first so rollback will restore even a partly applied state.
    const auto prior = std::move(instance.current);
    auto beforeRestore = prior;
    try {
        const auto& parameters = processor.getParameters();
        if (preset->decoded && int(preset->values.size()) == parameters.size()) {
            for (int i = 0; i < parameters.size(); ++i)
                if (preset->values[i] != ignored && parameters[i]->getValue() != preset->values[i])
                    parameters[i]->setValueNotifyingHost(preset->values[i]);
            // A preset may include unexposed routing, a loaded IR, etc. Only
            // take the parameter path if it reproduces the complete state.
            fx.flushParameters();
            if (prior && preset->verifiedFrom.lock() == prior && valuesMatch(fx, preset->values)) {
                instance.current = preset;
                return;
            }
            beforeRestore = read(instance);
            if (beforeRestore == preset) {
                preset->verifiedFrom = prior;
                instance.current = preset;
                return;
            }
        }
        if (!fx.restore(preset->bytes)) throw GraphError(recallError);
        auto decoded = read(instance);
        // setStateInformation has no success result. A silent no-op must
        // not let a different preset inherit the previous scene's sound.
        if ((decoded == beforeRestore && decoded->bytes != preset->bytes) ||
            (preset->decoded && decoded->values != preset->values))
            throw GraphError(recallError);
        binding.preset = instance.current = std::move(decoded);
    } catch (...) {
        throw GraphError(recallError);
    }
}

void Racks::recall(const Rack& rack) {
    for (const auto& [_, binding] : rack)
        if (binding->instance && binding->preset && !binding->instance->effect->failed()) {
            apply(*binding);
            static_cast<Vst&>(*binding->instance->effect).captured();
        }
}

bool Racks::save(const Rack& rack) {
    bool saved = true;
    for (const auto& [_, binding] : rack) {
        if (!binding->dirty) continue;
        const auto& bytes = binding->preset->bytes;
        if (binding->file.getParentDirectory().createDirectory().wasOk() &&
            binding->file.replaceWithData(bytes.getData(), bytes.getSize())) {
            binding->stored = true;
            binding->dirty = false;
        } else
            saved = false;
    }
    return saved;
}
} // namespace kotoa
