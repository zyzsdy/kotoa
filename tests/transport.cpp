// SPDX-License-Identifier: AGPL-3.0-only
#include "Channel.h"
#include "ClockFifo.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>

using namespace kotoa;
using namespace kotoa::transport;

namespace {
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "failed at line " << __LINE__ << ": " #x "\n";                                      \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)
void verifyEndpoints() {
    std::array<transport::Channel, 8> lines{};
    for (auto& c : lines) c.setActive(true);
    Packet packet{};
    packet.protocol = version;
    packet.enabled = 255;
    auto transfer = [&](unsigned index) {
        packet.running = packet.drops = 0;
        for (unsigned i = 0; i < 8; ++i) lines[i].transfer(packet, i, index * 50000ull);
        CHECK(packet.running == 255);
    };
    transfer(1);
    for (unsigned i = 0; i < 4; ++i) {
        for (int j = 0; j < 2 * int(quantum); ++j) lines[i].playback({short(100 + i), short(-100 - int(i))});
        for (auto& frame : packet.mic[i]) frame = {short(i + 1), short(-int(i) - 1)};
    }
    transfer(2);
    for (unsigned i = 0; i < 4; ++i) {
        // The first packet was silent. Consume its complete 5 ms, not just the first sample.
        for (unsigned j = 0; j < quantum; ++j) CHECK(lines[4 + i].capture().left == 0);
        for (const auto& frame : packet.play[i]) {
            CHECK(frame.left == int(i) + 100);
            CHECK(frame.right == -int(i) - 100);
        }
    }
    transfer(3);
    transfer(4);
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < quantum; ++j) {
            const auto frame = lines[4 + i].capture();
            CHECK(frame.left == int(i) + 1 && frame.right == -int(i) - 1);
        }
    packet.enabled &= ~(1u << 6);
    transfer(5);
    CHECK(lines[6].capture().left == 0);
    CHECK(lines[7].capture().left == 4);
    for (auto& c : lines) c.disconnect();
    for (unsigned i = 0; i < 4; ++i) CHECK(lines[i + 4].capture().left == 0);
    lines[7].setActive(false);
    packet.running = 0;
    lines[7].transfer(packet, 7, 1000000);
    CHECK(!(packet.running & (1u << 7)));
    Queue fifo{};
    for (unsigned i = 0; i < capacity + 5; ++i) fifo.push({short(i), 0});
    CHECK(fifo.overruns == 5 && fifo.count == capacity && fifo.pop().left == 5);
    fifo.clear();
    CHECK(fifo.pop().left == 0 && fifo.underruns == 1);
    std::cout << "4 Play / 4 Mic isolated, disconnect and starvation produce silence\n";
}

void packetTiming() {
    ClockFifo q;
    q.setPeriod(480);
    std::array<ClockFifo::Pair, 480> in;
    in.fill({.4f, -.4f});
    std::array<ClockFifo::Pair, 240> out{};
    // One 10 ms USB packet per two engine blocks. Delay every 37th
    // packet by one 5 ms tick, without changing the source clock.
    int delayed = 0;
    for (int i = 0; i < 12000; ++i) {
        if (i % 2 == 0) {
            if (i && i % 74 == 0)
                delayed = 1;
            else
                q.push(in.data(), 480);
        } else if (delayed) {
            q.push(in.data(), 480);
            delayed = 0;
        }
        q.take(out.data(), 240);
        if (i > 6) CHECK(out.front().l == .4f && out.back().r == -.4f);
    }
    CHECK(q.errors == 0 && std::abs(q.correction.load()) < 40);
    // Force a real starvation, verify the last good value does not jump
    // to silence and recovery does not abruptly restore a full-scale step.
    for (int i = 0; i < 10 && !q.errors; ++i) q.take(out.data(), 240);
    CHECK(q.underruns == 1 && out.back().l == 0);
    for (int i = 0; i < 3; ++i) q.push(in.data(), 480);
    q.take(out.data(), 240);
    CHECK(out[0].l > 0 && out[0].l < .01f && out.back().l == .4f);
    q.markDiscontinuity();
    CHECK(q.discontinuities == 1 && q.errors == 2);
    q.discard();
    q.take(out.data(), 240);
    CHECK(out.front().l == 0 && out.back().r == 0);
    std::cout << "10 ms bursts, jitter, underrun and soft recovery passed\n";
}
void packetEdges() {
    // Sweep a full engine quantum. A USB packet loss can put a polarity
    // reversal, or the end of valid samples, anywhere inside a block.
    float worst = 0;
    for (unsigned offset = 0; offset < 240; ++offset) {
        ClockFifo fifo;
        std::array<ClockFifo::Pair, 1440> packet;
        std::array<ClockFifo::Pair, 240> out;
        packet.fill({.75f, -.75f});
        fifo.push(packet.data(), 1000 + offset);
        fifo.take(out.data(), 240);
        CHECK(out.back().l == .75f);
        fifo.markDiscontinuity();
        packet.fill({-.75f, .75f});
        fifo.push(packet.data(), 1440);
        float previous = .75f;
        bool reached = false;
        for (int i = 0; i < 15; ++i) {
            fifo.take(out.data(), 240);
            for (auto frame : out) {
                reached |= frame.l == -.75f;
                worst = std::max(worst, std::abs(frame.l - previous));
                CHECK(frame.l == -frame.r);
                previous = frame.l;
            }
        }
        CHECK(reached && previous == 0 && fifo.discontinuities == 1 && fifo.underruns == 1);
        fifo.push(packet.data(), 1440);
        fifo.take(out.data(), 240);
        CHECK(std::abs(out.front().l) < .01f && out.back().l == -.75f);
        packet.fill({.75f, -.75f});
        for (int i = 0; i < 4; ++i) fifo.push(packet.data(), 1440);
        fifo.take(out.data(), 240);
        CHECK(fifo.overruns == 1 && std::abs(out.front().l + .75f) < .017f && out.back().l == .75f);
    }
    CHECK(worst < .017f);
    std::cout << "240 packet alignments, max step across gap and starvation: " << worst << "\n";
}
void drift(int ppm) {
    ClockFifo queue;
    std::array<ClockFifo::Pair, 241> data;
    data.fill({.25f, -.25f});
    queue.push(data.data(), 240);
    queue.push(data.data(), 240);
    queue.push(data.data(), 240);
    std::array<ClockFifo::Pair, 240> out{};
    long long fraction = 0;
    constexpr int minutes = 30;
    for (unsigned i = 0; i < minutes * 60 * 200; ++i) {
        fraction += 240 * ppm;
        const auto extra = int(fraction / 1000000);
        fraction -= extra * 1000000;
        queue.push(data.data(), 240 + extra);
        queue.take(out.data(), 240);
        if (i % 100 == 0) {
            CHECK(out[0].l == .25f && out.back().r == -.25f);
            CHECK(queue.fill() < 1800);
        }
    }
    CHECK(queue.errors == 0);
    CHECK(std::abs(queue.correction - ppm) < 8);
    std::cout << "simulated " << minutes << " min @ " << ppm << " ppm, " << queue.fill()
              << " frames, correction " << queue.correction << " ppm, zero xruns\n";
    queue.discard();
    queue.take(out.data(), 240);
    CHECK(out[0].l == 0 && out.back().r == 0);
}
} // namespace
int main() {
    verifyEndpoints();
    packetTiming();
    packetEdges();
    drift(-250);
    drift(250);
}
