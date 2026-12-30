// SPDX-License-Identifier: AGPL-3.0-only
// A smoke test for the device-independent pacing loop. Individual late
// wakes alone do not detect a 5.3 ms effective period on Windows.
#include "Timing.h"
#include <cstdio>

int main() {
    using namespace std::chrono;
    using Clock = kotoa::PeriodicClock::Clock;
    kotoa::PeriodicClock timer;
    kotoa::AudioPriority priority;
    if (!timer.start()) return 1;
    const auto start = timer.deadline - timer.period;
    constexpr int blocks = 1000;
    for (int i = 1; i <= blocks; ++i) {
        if (!timer.wait() || Clock::now() < start + i * 5ms) return 1;
    }
    const auto elapsed = duration<double, std::milli>(Clock::now() - start).count();
    std::printf("QPC: %d x 5 ms, elapsed %.3f ms\n", blocks, elapsed);
    if (elapsed < 5000 || elapsed > 5075) return 1;
    const auto change = timer.deadline - timer.period;
    timer.changePeriod(2500us);
    if (timer.deadline != change + 2500us) return 1;
    for (int i = 1; i <= 800; ++i)
        if (!timer.wait() || Clock::now() < change + i * 2500us) return 1;
    const auto fast = duration<double, std::milli>(Clock::now() - change).count();
    std::printf("QPC: 800 x 2.5 ms, elapsed %.3f ms\n", fast);
    if (fast < 2000 || fast > 2075) return 1;
    const auto resume = timer.deadline - timer.period;
    timer.changePeriod(5ms);
    if (timer.deadline != resume + 5ms || !timer.wait() || Clock::now() < resume + 5ms) return 1;
    // A suspension must reset the timeline, not replay the missing hour.
    timer.deadline = Clock::now() - 1h;
    const auto before = Clock::now();
    if (!timer.wait() || timer.deadline < before + 5ms || timer.deadline > Clock::now() + 5ms) return 1;
    return 0;
}
