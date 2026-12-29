// SPDX-License-Identifier: AGPL-3.0-only
#include "AudioLink.h"
#include "Timing.h"
#include <obs-module.h>
#include <algorithm>
#include <thread>
#include <cmath>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char* obs_module_description(void) {
    return "Kotoa local audio source · 48 kHz stereo";
}
MODULE_EXPORT const char* obs_module_name(void) {
    return "Kotoa Audio";
}
MODULE_EXPORT const char* obs_module_author(void) {
    return "Kotoa contributors";
}

namespace {
using namespace kotoa::obslink;
unsigned selectedBus(obs_data_t* settings) {
    const auto selected = obs_data_get_int(settings, "bus");
    return selected >= 1 && selected <= buses ? static_cast<unsigned>(selected) : 1;
}
class Receiver {
    obs_source_t* source;
    std::atomic<unsigned> bus;
    std::jthread thread;
    void output(const Frame* data, unsigned count, uint64_t timestamp) {
        obs_source_audio block{};
        block.data[0] = reinterpret_cast<const uint8_t*>(data);
        block.frames = count;
        block.speakers = SPEAKERS_STEREO;
        block.format = AUDIO_FORMAT_FLOAT;
        block.samples_per_sec = rate;
        block.timestamp = timestamp;
        obs_source_output_audio(source, &block);
    }
    void run(std::stop_token stop) {
        kotoa::PeriodicClock tick;
        if (!tick.start()) return;
        Subscriber sub;
        Audio audio{};
        constexpr unsigned pad = AUDIO_OUTPUT_FRAMES;
        constexpr unsigned lead = pad - frames;
        constexpr uint64_t leadNs = uint64_t(lead) * 1000000000 / rate;
        constexpr uint64_t padNs = uint64_t(pad) * 1000000000 / rate;
        constexpr std::array<Frame, pad> silence{};
        uint64_t stamp{}, next{}, lastEnd{};
        bool pendingTail = false;
        unsigned previous{};
        while (!stop.stop_requested()) {
            const unsigned target = bus.load();
            if (target != previous) {
                next = 0;
                pendingTail = false;
                previous = target;
            }
            if (!sub.connect(target)) {
                if (!tick.wait()) break;
                continue;
            }
            for (unsigned i = 0; i < 12 && target == bus.load() && sub.receive(audio, stamp); ++i) {
                // OBS uses QPC nanoseconds on Windows. Smooth wakeup jitter
                // while allowing a real discontinuity to reset the timeline.
                if (!next || stamp > next + 15000000) {
                    next = std::max(stamp, lastEnd);
                    // A mixer tick needs at least AUDIO_OUTPUT_FRAMES. Pad
                    // the preceding silence so the first partial tick of
                    // speech isn't discarded as a pending source.
                    if (next > lastEnd + leadNs && bus.load() == target)
                        output(silence.data(), lead, next - leadNs);
                }
                for (auto& sample : audio) {
                    if (!std::isfinite(sample.left) || std::abs(sample.left) > 1) sample.left = 0;
                    if (!std::isfinite(sample.right) || std::abs(sample.right) > 1) sample.right = 0;
                }
                if (bus.load() != target) break;
                output(audio.data(), frames, next);
                next += blockNs;
                lastEnd = next;
                pendingTail = true;
            }
            if (pendingTail && target == bus.load() && nowNs() > next + 10000000) {
                // Flush a final incomplete mixer tick without retaining or
                // looping audio from a paused or disconnected sender.
                output(silence.data(), pad, next);
                lastEnd = next + padNs;
                next = 0;
                pendingTail = false;
            }
            if (!tick.wait()) break;
        }
    }

  public:
    Receiver(obs_source_t* s, unsigned selected)
        : source(s), bus(selected), thread([this](std::stop_token stop) {
              try {
                  run(stop);
              } catch (...) { /* Do not propagate errors into OBS. */
              }
          }) {}
    void update(obs_data_t* data) { bus = selectedBus(data); }
};
} // namespace

bool obs_module_load(void) {
    obs_source_info info{};
    info.id = "kotoa_audio";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.icon_type = OBS_ICON_TYPE_AUDIO_INPUT;
    info.get_name = [](void*) { return "Kotoa 音频源"; };
    info.create = [](obs_data_t* settings, obs_source_t* source) -> void* {
        try {
            return new Receiver(source, selectedBus(settings));
        } catch (...) {
            return nullptr;
        }
    };
    info.destroy = [](void* data) { delete static_cast<Receiver*>(data); };
    info.get_defaults = [](obs_data_t* data) { obs_data_set_default_int(data, "bus", 1); };
    info.update = [](void* data, obs_data_t* settings) { static_cast<Receiver*>(data)->update(settings); };
    info.get_properties = [](void*) {
        auto* props = obs_properties_create();
        auto* list =
            obs_properties_add_list(props, "bus", "Kotoa 输出", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
        const char* labels[] = {"OBS 1", "OBS 2", "OBS 3", "OBS 4"};
        for (unsigned i = 0; i < buses; ++i) obs_property_list_add_int(list, labels[i], i + 1);
        return props;
    };
    obs_register_source(&info);
    return true;
}
