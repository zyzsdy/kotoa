// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Graph.h"
#include <chrono>
#include <xmmintrin.h>

namespace kotoa {
// The timer stays available for independent endpoints. ASIO takes over on the
// first callback, and gives the graph back only after callbacks have stopped.
// Engine::Edit relies on a single render owner even while draining ports.
class RenderClock {
  public:
    explicit RenderClock(Engine& owner) : engine(owner) {}
    std::atomic<float> cpu{};
    std::atomic<unsigned> late{};
    std::atomic<unsigned> externalFrames{}; // 48 kHz frames per hardware callback, zero on timer.

    void tick(int frames) noexcept {
        if (externalFrames.load() || busy.test_and_set(std::memory_order_acquire)) return;
        if (!externalFrames.load()) run(false, float(frames) / clockRate, [&] { engine.process(frames); });
        busy.clear(std::memory_order_release);
    }
    template <typename Render> bool callback(int frames, int rate, Render&& render) noexcept {
        externalFrames = (frames * clockRate + rate - 1) / rate;
        if (busy.test_and_set(std::memory_order_acquire)) return false;
        const auto csr = _mm_getcsr();
        _mm_setcsr(csr | 0x8040);
        run(true, float(frames) / rate, [&] { render(engine); });
        _mm_setcsr(csr);
        busy.clear(std::memory_order_release);
        return true;
    }

  private:
    using Clock = std::chrono::steady_clock;
    Engine& engine;
    std::atomic_flag busy{};
    bool previousExternal = false;
    Clock::time_point lastTime{};
    template <typename Render> void run(bool asio, float period, Render render) noexcept {
        const auto start = Clock::now();
        if (asio == previousExternal && lastTime != Clock::time_point{} &&
            std::chrono::duration<float>(start - lastTime).count() > 1.8f * period)
            ++late;
        previousExternal = asio;
        lastTime = start;
        render();
        const float duration = std::chrono::duration<float>(Clock::now() - start).count();
        cpu = std::lerp(cpu.load(), duration * 100.f / period, .05f);
    }
};
} // namespace kotoa
