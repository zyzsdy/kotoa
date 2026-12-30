// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <windows.h>
#include <avrt.h>
#include <chrono>

namespace kotoa {
struct AudioPriority {
    DWORD id = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &id);
    ~AudioPriority() {
        if (task) AvRevertMmThreadCharacteristics(task);
    }
};
struct Handle {
    HANDLE value = nullptr;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
    operator HANDLE() const noexcept { return value; }
};
struct PeriodicClock {
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline{};
    std::chrono::microseconds period{};
    Handle timer{
        CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)};
    bool start(int ms = 5) {
        if (!timer.value) timer.value = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        period = std::chrono::milliseconds(ms);
        deadline = Clock::now() + period;
        return timer.value && ms > 0;
    }
    void changePeriod(std::chrono::microseconds next) noexcept {
        // Keep the last scheduled boundary as the origin. Restarting the
        // timer at "now" would introduce drift on every device transition.
        deadline += next - period;
        period = next;
    }
    // A periodic waitable timer can accumulate rounding error even at high
    // resolution. Anchor every quantum to QPC, not to the previous wakeup.
    bool wait() {
        for (;;) {
            const auto now = Clock::now();
            if (now >= deadline) {
                // Recover short scheduling hiccups. Do not replay a backlog
                // of stale audio after standby or a blocked plug-in.
                if (now - deadline >= period * 4) deadline = now;
                deadline += period;
                return true;
            }
            using Ticks = std::chrono::duration<long long, std::ratio<1, 10000000>>;
            LARGE_INTEGER due{};
            due.QuadPart = -std::chrono::ceil<Ticks>(deadline - now).count();
            if (!SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) ||
                WaitForSingleObject(timer, 100) != WAIT_OBJECT_0)
                return false;
        }
    }
};
} // namespace kotoa
