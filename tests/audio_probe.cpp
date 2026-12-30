// SPDX-License-Identifier: AGPL-3.0-only
// Explicitly opt-in physical clock probe. Never send captured audio to the
// renderer, disk, network, logs or plug-ins. The output buffer stays zero.
#include "Devices.h"
#include "Timing.h"
#include <cstdio>

using namespace kotoa;
namespace {
int period(const Text& mode) {
    if (mode == "shared") return -1;
    if (mode == "min") return 0;
    for (int ms : {5, 10, 20})
        if (mode == Text(ms)) return ms;
    return -2;
}
void printStream(const char* name, const Port& port) {
    if (port.exclusiveMs < 0 || !port.ready) return;
    const auto format = port.mixFormat.load();
    const auto frames = port.periodFrames.load();
    std::printf("%s exclusive %u Hz, %u ch, %u frames (%.3f ms), reported latency us=%d\n", name, format.rate,
                format.channels, frames, 1000. * frames / format.rate, port.streamLatencyUs.load());
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    const bool exclusive = argc == 7 && Text(argv[1]) == "--exclusive-timing";
    if (!exclusive && (argc != 5 || Text(argv[1]) != "--silent-timing")) {
        std::puts("audio_probe --silent-timing \"exact capture name\" \"exact playback name\" seconds");
        std::puts("audio_probe --exclusive-timing \"exact capture name\" \"exact playback name\" seconds "
                  "capture_mode render_mode  (each shared|min|5|10|20)");
        return 2;
    }
    const int seconds = Text(argv[4]).getIntValue();
    const int inputMs = exclusive ? period(argv[5]) : -1;
    const int outputMs = exclusive ? period(argv[6]) : -1;
    if (seconds < 5 || seconds > 180 || Text(seconds) != Text(argv[4]) || inputMs < -1 || outputMs < -1 ||
        (exclusive && inputMs < 0 && outputMs < 0))
        return 2;
    juce::ScopedJuceInitialiser_GUI init;
    HardwareInfo input{}, output{};
    for (const auto& endpoint : Devices::enumerate()) {
        if (endpoint.kind == Kind::source && endpoint.name == Text(argv[2])) {
            if (!input.id.empty()) return 2;
            input = endpoint;
        } else if (endpoint.kind == Kind::destination && endpoint.name == Text(argv[3])) {
            if (!output.id.empty()) return 2;
            output = endpoint;
        }
    }
    if (input.id.empty() || output.id.empty() || (inputMs >= 0 && !input.canUseExclusive()) ||
        (outputMs >= 0 && !output.canUseExclusive())) {
        std::puts("Specified endpoint not found or ineligible for exclusive mode. No fallback.");
        return 2;
    }
    Engine engine;
    RenderClock cadence(engine);
    Port mic(input.id, Kind::source, engine.panic, &cadence);
    Port playback(output.id, Kind::destination, engine.panic, &cadence);
    mic.exclusiveMs = inputMs;
    playback.exclusiveMs = outputMs;
    mic.resume(input);
    playback.resume(output);
    for (int i = 0; i < 6000 && (mic.opening || playback.opening); ++i) Sleep(5);
    printStream("capture", mic);
    printStream("render", playback);
    struct Row {
        double ms, worst;
        unsigned in, out, errIn, errOut;
    };
    std::array<Row, 36> rows{};
    int filled = 0;
    const int frames = int(cadence.timerFrames());
    cadence.renderFrames = frames;
    const int perSecond = clockRate / frames;
    const int total = seconds * perSecond;
    int ticks = 0;
    {
        using Clock = std::chrono::steady_clock;
        const Block silence{};
        Block scratch;
        PeriodicClock clock;
        AudioPriority priority;
        auto start = Clock::now(), prev = start;
        double worst = 0;
        if (!clock.start()) return 3;
        clock.changePeriod(std::chrono::microseconds(1000000 / perSecond));
        while (ticks < total && mic.running && playback.running && clock.wait()) {
            const auto now = Clock::now();
            worst = std::max(worst, std::chrono::duration<double, std::milli>(now - prev).count());
            prev = now;
            mic.read(scratch, frames, uint64_t(ticks) * frames);
            scratch.clear(frames);
            playback.write(silence, frames);
            if (++ticks % (5 * perSecond) == 0) {
                rows[filled++] = {std::chrono::duration<double, std::milli>(now - start).count(),
                                  worst,
                                  mic.fifo.fill(),
                                  playback.fifo.fill(),
                                  mic.fifo.errors.load(),
                                  playback.fifo.errors.load()};
                worst = 0;
            }
        }
    }
    mic.shutdown();
    playback.shutdown();
    std::printf("ticks=%d captureHR=%08X renderHR=%08X\n", ticks, mic.code.load(), playback.code.load());
    std::printf("firstPacketFlags=%u gaps=%u inputUnder=%u inputOver=%u outputUnder=%u outputOver=%u\n",
                mic.initialGap.load(), mic.fifo.discontinuities.load(), mic.fifo.underruns.load(),
                mic.fifo.overruns.load(), playback.fifo.underruns.load(), playback.fifo.overruns.load());
    for (int i = 0; i < filled; ++i) {
        const auto& r = rows[i];
        std::printf("nominal=%d elapsed=%.3fms maxInterval=%.3fms capture=%u/%u render=%u/%u (fill/errors)\n",
                    (i + 1) * 5, r.ms, r.worst, r.in, r.errIn, r.out, r.errOut);
    }
    return ticks == total ? 0 : 1;
}
