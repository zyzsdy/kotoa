// SPDX-License-Identifier: AGPL-3.0-only
// Local test DLL only. Gain is public, trim is saved only in the state chunk.
#include <pluginterfaces/vst2.x/aeffect.h>
#include <cstddef>
#include <cstring>

static_assert(offsetof(AEffect, uniqueID) == 112 && offsetof(AEffect, processReplacing) == 120);
static_assert(sizeof(VstPinProperties) == 128 && sizeof(VstSpeakerProperties) == 112);
static_assert(sizeof(VstSpeakerArrangement) == 8 + 8 * 112);
static_assert(sizeof(MidiKeyName) >= 8 + kVstMaxNameLen);
static_assert(sizeof(VstTimeInfo) == 88 && offsetof(VstTimeInfo, flags) == 84);

namespace {
int instances = 0, preparations = 0, loads = 0, snapshots = 0;
bool ignoreNextLoad = false;
constexpr int shellId = 0x4b746761;
constexpr int firstId = 0x4b746731;
constexpr int secondId = 0x4b746732;
struct Gain {
    AEffect api{};
    struct {
        float gain = .5f, trim = 1.f;
    } settings;
    int next = 0;
    audioMasterCallback host{};
    double position = 0;
};
Gain& instance(AEffect* effect) {
    return *static_cast<Gain*>(effect->object);
}
VstIntPtr dispatch(AEffect* effect, int opcode, int index, VstIntPtr size, void* data, float) {
    auto& state = instance(effect);
    switch (opcode) {
    case effClose:
        delete &state;
        return 1;
    case effMainsChanged:
        if (size) ++preparations;
        return 1;
    case effGetVstVersion:
        return 2400;
    case effGetPlugCategory:
#ifdef KOTOA_MOCK_SHELL
        if (effect->uniqueID == shellId) return kPlugCategShell;
#endif
        return kPlugCategEffect;
    case effShellGetNextPlugin:
        if (effect->uniqueID != shellId || state.next >= 2) return 0;
        std::memcpy(data, state.next == 0 ? "Gain A" : "Gain B", 7);
        return state.next++ == 0 ? firstId : secondId;
    case effGetVendorString:
        std::memcpy(data, "Kotoa", 6);
        return 1;
    case effGetEffectName:
        std::memcpy(data, "Test Gain", 10);
        return 1;
    case effGetParamName:
        std::memcpy(data, "Gain", 5);
        return 1;
    case effGetInputProperties:
    case effGetOutputProperties: {
        auto& pin = *static_cast<VstPinProperties*>(data);
        pin = {};
        pin.flags = index == 0 ? 3 : 1;
        return 1;
    }
    case effGetChunk:
        ++snapshots;
        *static_cast<void**>(data) = &state.settings;
        return sizeof(state.settings);
    case effSetChunk:
        if (size != sizeof(state.settings)) return 0;
        ++loads;
        if (ignoreNextLoad) {
            ignoreNextLoad = false;
            return 0;
        }
        std::memcpy(&state.settings, data, sizeof(state.settings));
        return 1;
    default:
        return 0;
    }
}
} // namespace

extern "C" __declspec(dllexport) void ignoreNextState() {
    ignoreNextLoad = true;
}

extern "C" __declspec(dllexport) void setHiddenTrim(AEffect* effect, float trim) {
    instance(effect).settings.trim = trim;
}

extern "C" __declspec(dllexport) int instanceCount() {
    return instances;
}
extern "C" __declspec(dllexport) int prepareCount() {
    return preparations;
}
extern "C" __declspec(dllexport) int snapshotCount() {
    return snapshots;
}
extern "C" __declspec(dllexport) int stateLoadCount() {
    return loads;
}

extern "C" __declspec(dllexport) AEffect* VSTPluginMain(audioMasterCallback host) {
    if (!host || host(nullptr, audioMasterVersion, 0, 0, nullptr, 0) < 2400) return nullptr;
    auto* gain = new Gain;
    ++instances;
    gain->host = host;
    auto& api = gain->api;
    api.magic = kEffectMagic;
    api.uniqueID = shellId;
#ifdef KOTOA_MOCK_SHELL
    if (const auto uid = host(nullptr, audioMasterCurrentId, 0, 0, nullptr, 0)) {
        api.uniqueID = int(uid);
        gain->settings.gain = uid == firstId ? .25f : .75f;
    }
#endif
    api.version = 1;
    api.object = gain;
    api.numInputs = api.numOutputs = 2;
    api.numPrograms = api.numParams = 1;
    api.flags = effFlagsProgramChunks | effFlagsCanReplacing;
    api.dispatcher = dispatch;
    api.setParameter = [](AEffect* e, int, float v) { instance(e).settings.gain = v; };
    api.getParameter = [](AEffect* e, int) { return instance(e).settings.gain; };
    api.processReplacing = [](AEffect* e, float** in, float** out, int frames) {
        auto& state = instance(e);
        const auto* time =
            reinterpret_cast<const VstTimeInfo*>(state.host(e, audioMasterGetTime, 0, 0, nullptr, 0));
        const bool playing =
            time && (time->flags & kVstTransportPlaying) && time->samplePos == state.position;
        state.position += frames;
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < frames; ++s) {
                const float sample = playing ? in[c][s] * state.settings.gain * state.settings.trim : 0.f;
                if (e->flags & effFlagsCanReplacing)
                    out[c][s] = sample;
                else
                    out[c][s] += sample;
            }
    };
    if (api.uniqueID == secondId) {
        api.flags &= ~effFlagsCanReplacing;
        api.process = api.processReplacing;
        api.processReplacing = nullptr;
    }
    return &api;
}
