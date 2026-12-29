// SPDX-License-Identifier: AGPL-3.0-only
// Explicitly opt-in physical clock probe. Never send captured audio to the
// renderer, disk, network, logs or plug-ins. The output buffer stays zero.
#include "Devices.h"
#include "Timing.h"
#include <cstdio>

using namespace kotoa;
int wmain(int argc, wchar_t** argv) {
    if (argc != 5 || Text(argv[1]) != "--silent-timing") {
        std::puts("audio_probe --silent-timing \"exact capture name\" \"exact playback name\" seconds");
        return 2;
    }
    const int seconds = Text(argv[4]).getIntValue();
    if (seconds < 5 || seconds > 180) return 2;
    juce::ScopedJuceInitialiser_GUI init;
    Id input, output;
    for (const auto& endpoint : Devices::enumerate()) {
        if (endpoint.kind == Kind::source && endpoint.name == Text(argv[2])) {
            if (!input.empty()) return 2;
            input = endpoint.id;
        } else if (endpoint.kind == Kind::destination && endpoint.name == Text(argv[3])) {
            if (!output.empty()) return 2;
            output = endpoint.id;
        }
    }
    if (input.empty() || output.empty()) {
        std::puts("Specified endpoint not found. No fallback.");
        return 2;
    }
    std::atomic<bool> panic{};
    Port mic(input, Kind::source, panic), playback(output, Kind::destination, panic);
    mic.resume();
    playback.resume();
    for (int i = 0; i < 6000 && (mic.opening || playback.opening); ++i) Sleep(5);
    struct Row {
        double ms, worst;
        unsigned in, out, errIn, errOut;
    };
    std::array<Row, 36> rows{};
    int filled = 0;
    const int total = seconds * 200;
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
        while (ticks < total && mic.running && playback.running && clock.wait()) {
            const auto now = Clock::now();
            worst = std::max(worst, std::chrono::duration<double, std::milli>(now - prev).count());
            prev = now;
            mic.read(scratch, 240, ticks * 240ull);
            scratch.clear(240);
            playback.write(silence, 240);
            if (++ticks % 1000 == 0) {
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
