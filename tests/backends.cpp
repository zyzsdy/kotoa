// SPDX-License-Identifier: AGPL-3.0-only
#include "Banana.h"
#include "Devices.h"
#include <mmreg.h>
#include <iostream>
#include <cstdlib>
using namespace kotoa;
extern "C" __declspec(dllimport) long WINAPI TestScenario(int);
extern "C" __declspec(dllimport) long WINAPI TestHistory();
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "failed: " #x " line " << __LINE__ << "\n";                                         \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)
namespace {
void endpoints() {
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, 44100, 88200, 2, 16, 0};
    const auto mono = DeviceFormat::fromBlob(&format, sizeof(format));
    CHECK(mono.rate == 44100 && mono.channels == 1 && mono.clientChannels() == 1);
    format.nChannels = 2;
    format.nSamplesPerSec = 96000;
    const auto stereo = DeviceFormat::fromBlob(&format, sizeof(format));
    CHECK(stereo.rate == 96000 && stereo.channels == 2 && stereo.clientChannels() == 2);
    const float samples[]{.5f, -.25f};
    const auto single = mono.readClientFrame(samples);
    CHECK(single.l == .5f && single.r == .5f);
    const auto pair = stereo.readClientFrame(samples);
    CHECK(pair.l == .5f && pair.r == -.25f);
    float output[]{0, 23};
    mono.writeClientFrame(output, pair);
    CHECK(output[0] == .125f && output[1] == 23);
    stereo.writeClientFrame(output, pair);
    CHECK(output[0] == .5f && output[1] == -.25f);
    format.nChannels = 8;
    const auto surround = DeviceFormat::fromBlob(&format, sizeof(format));
    CHECK(surround.channels == 8 && surround.clientChannels() == 2);
    CHECK(!DeviceFormat{}.clientChannels());
    CHECK(!DeviceFormat::fromBlob(nullptr, 0).known());
    CHECK(!DeviceFormat::fromBlob(&format, sizeof(format) - 1).known());
    format.cbSize = 22;
    CHECK(!DeviceFormat::fromBlob(&format, sizeof(format)).known());
    format.cbSize = 0;
    format.nChannels = 0;
    CHECK(!DeviceFormat::fromBlob(&format, sizeof(format)).known());
    std::cout << "Endpoint format, mono/stereo selection and malformed property checks passed\n";
    const Text vb("VB-Audio Virtual Cable");
    using enum EndpointRole;
    CHECK(classifyEndpoint(Kind::destination, {}, vb, "CABLE Input", "renamed") == cableSend);
    CHECK(classifyEndpoint(Kind::source, {}, vb, "CABLE Output", "renamed") == cableOther);
    CHECK(classifyEndpoint(Kind::destination, {}, vb, "CABLE In 16 Ch", "renamed") == cableOther);
    CHECK(classifyEndpoint(Kind::destination, {}, "VB-Audio Cable A", "CABLE-A Input", {}) == regular);
    CHECK(classifyEndpoint(Kind::destination, {}, "Realtek", "CABLE Input",
                           "CABLE Input (VB-Audio Virtual Cable)") == regular);
    CHECK(classifyEndpoint(Kind::destination, "{b961f7fd-8c2d-4378-9da3-5a3a89511b74}", {}, {}, {}) ==
          cableSend);
    CHECK(classifyEndpoint(Kind::source, {}, "VB-Audio Voicemeeter VAIO", "Voicemeeter Out B1", {}) ==
          voicemeeter);
    HardwareInfo input{"capture:1", Kind::source, "test", cableOther};
    CHECK(input.managed(Backend::cable) && !input.managed(Backend::native));
    input.systemDefault = true;
    CHECK(!input.usableDefault(Backend::cable));
    input.role = voicemeeter;
    CHECK(input.usableDefault(Backend::cable) && !input.usableDefault(Backend::banana));
    HardwareInfo monitor{"render:1", Kind::destination, "monitor", voicemeeter};
    monitor.systemDefault = true;
    CHECK(!monitor.usableDefault(Backend::cable));
    monitor.role = regular;
    CHECK(monitor.usableDefault(Backend::cable));
    monitor.systemDefault = false;
    CHECK(!monitor.usableDefault(Backend::cable));
    std::cout << "VB-CABLE recognition, direction and feedback protection passed\n";
}

void instances() {
    AppTarget one{LR"(C:\App Path\播放器.exe)", 101, 1000, true};
    AppTarget two{one.image, 202, 2000, false};
    auto single = appEndpoints({one}, {}, {});
    CHECK(single.size() == 1 && single.front().playing);
    const auto base = single.front().id;
    CHECK(base == R"(process:c:\app path\播放器.exe)");
    auto together = appEndpoints({two, one}, single, {base});
    CHECK(together[1].id == base && together[0].id != base);
    const auto specific = together[0].id;
    auto remaining = appEndpoints({two}, together, {specific});
    CHECK(remaining.size() == 1 && remaining.front().id == specific);
    ++two.created; // same PID, new instance: never reuse a scoped identity
    auto reused = appEndpoints({one, two}, remaining, {specific});
    CHECK(reused[1].id != specific && reused[0].id != reused[1].id);
    std::cout << "Process instance appearance, exit and PID reuse passed\n";
}

void remote(const std::wstring& path) {
    std::atomic<bool> panic{}, launching{}, connected{};
    std::array<std::shared_ptr<Port>, 8> ports;
    for (int i = 0; i < 8; ++i)
        ports[i] = std::make_shared<Port>(std::string(i < 4 ? "play:" : "mic:") + std::to_string(i % 4 + 1),
                                          i < 4 ? Kind::source : Kind::destination, panic);
    // Digits denote login / run(2) / register / start / stop / release / logout.
    struct Case {
        int scenario, fault, history;
    };
    for (const Case test :
         {Case{0, 0, 1234567}, Case{1, 0, 134567}, Case{2, 4, 17}, Case{3, 5, 137}, Case{4, 6, 13467},
          Case{5, 6, 134567}, Case{6, 3, 127}, Case{7, 2, 1}, Case{8, 7, 134567}}) {
        TestScenario(test.scenario);
        BananaAudio audio{ports, panic};
        launching = true;
        int result = -1;
        std::jthread run([&](std::stop_token token) {
            result = runBananaClient(token, path, audio, launching, connected);
        });
        if (!test.fault) {
            for (int i = 0; i < 150 && !connected; ++i) Sleep(5);
            CHECK(connected && !launching && audio.beats == 1);
            run.request_stop();
        }
        run.join();
        CHECK(result == test.fault && TestHistory() == test.history);
        CHECK(!launching && !connected);
    }
    std::cout << "Remote x64 ABI: 9 start, busy, failure and cleanup scenarios passed\n";
}
void banana(int hz, int period) {
    std::atomic<bool> panic{};
    Devices devices(panic);
    std::array<std::shared_ptr<Port>, 8> ports{};
    for (int i = 0; i < 8; ++i) {
        const bool input = i < 4;
        ports[i] = devices.bind(std::string(input ? "play:" : "mic:") + std::to_string(i % 4 + 1),
                                input ? Kind::source : Kind::destination);
        if (i % 4 < 2) ports[i]->resume();
    }
    BananaAudio adapter{ports, panic};
    BananaBuffers io{hz, period, 62, 40};
    std::array<std::vector<float>, 62> r;
    std::array<std::vector<float>, 40> w;
    for (int c = 0; c < 62; ++c) {
        r[c].assign(period, (c + 1) * .01f);
        io.read[c] = r[c].data();
    }
    for (int c = 0; c < 40; ++c) {
        w[c].assign(period, .87f);
        io.write[c] = w[c].data();
    }
    Block first, second, play;
    first[0].fill(.12f);
    first[1].fill(-.11f);
    second[0].fill(-.24f);
    second[1].fill(.28f);
    for (int i = 0; i < 1200; ++i) ports[4]->write(first, 240);
    CHECK(ports[4]->fifo.fill() == 0 && ports[4]->fifo.errors == 0); // slow launch
    long long sampleTime{};
    const int step = 240;
    for (int i = 0; i < 1600; ++i) {
        CHECK(BananaAudio::callback(&adapter, 20, &io, 0) == 0);
        CHECK(!adapter.formatError);
        // A-buses retain Banana's original mix. B-buses are independent
        // stereo; no input or unused surround channel can pass unchecked.
        CHECK(w[0] == r[22] && w[23] == r[45]);
        CHECK(w[26].front() == 0 && w[39].back() == 0);
        if (i > 48) {
            CHECK(w[24].front() == .12f && w[25].back() == -.11f);
            CHECK(w[32].front() == -.24f && w[33].back() == .28f);
        }
        sampleTime += static_cast<long long>(period) * clockRate;
        while (sampleTime >= step * hz) {
            sampleTime -= step * hz;
            for (int c = 0; c < 2; ++c) {
                ports[c]->read(play, step, 0);
                if (i > 48) {
                    CHECK(play[0][0] == r[6 + 8 * c][0]);
                    CHECK(play[1][step - 1] == r[7 + 8 * c][0]);
                }
            }
            ports[4]->write(first, step);
            ports[5]->write(second, step);
        }
    }
    for (const int i : {0, 1, 4, 5}) CHECK(ports[i]->fifo.errors == 0);
    panic = true;
    adapter.process(io);
    CHECK(w[24][0] == 0 && w[33][period - 1] == 0);
    panic = false;
    ports[4]->shutdown();
    adapter.process(io);
    CHECK(w[24][period - 1] == 0 && w[25][0] == 0);
    io.inputs = 98;
    adapter.process(io);
    CHECK(adapter.formatError);
    std::cout << "Banana MAIN " << hz << " Hz / " << period
              << " frames: channel separation and guarded outputs passed\n";
}

void simultaneousOutputs() {
    std::atomic<bool> panic{};
    Devices devices(panic);
    Graph graph;
    std::array<std::shared_ptr<Port>, obslink::buses> ports;
    std::array<obslink::Subscriber, obslink::buses> readers;
    for (unsigned i = 0; i < ports.size(); ++i) {
        Node target{};
        target.device = "obs:" + std::to_string(i + 1);
        target.kind = Kind::destination;
        graph.nodes.push_back(target);
        ports[i] = devices.bind(target.device, target.kind);
    }
    devices.activate(graph, Backend::cable);
    for (unsigned i = 0; i < ports.size(); ++i) {
        devices.resume(ports[i]->id);
        CHECK(readers[i].connect(i + 1));
    }
    obslink::Subscriber second;
    CHECK(second.connect(1));
    Block mix;
    obslink::Audio audio{};
    uint64_t stamp{};
    for (unsigned packet = 0; packet < 100; ++packet) {
        for (unsigned i = 0; i < ports.size(); ++i) {
            mix[0].fill(float(i + 1) * .125f);
            mix[1].fill(-float(packet + 1) / 128);
            ports[i]->write(mix, 240);
        }
        for (unsigned i = 0; i < ports.size(); ++i) {
            CHECK(readers[i].receive(audio, stamp));
            CHECK(audio.front().left == float(i + 1) * .125f &&
                  audio.back().right == -float(packet + 1) / 128);
        }
        CHECK(second.receive(audio, stamp) && audio.back().left == .125f);
    }
    devices.stopAll();
    for (auto& reader : readers) CHECK(!reader.receive(audio, stamp));
    std::cout << "Four simultaneous OBS buses and independent subscribers passed\n";
}

void link() {
    std::atomic<bool> panic{};
    Devices devices(panic);
    Graph graph;
    Node destination;
    destination.device = "obs:2";
    destination.kind = Kind::destination;
    graph.nodes.push_back(destination);
    auto port = devices.bind("obs:2", Kind::destination);
    CHECK(!obslink::Publisher::listening(2));
    obslink::Subscriber receiver;
    devices.activate(graph, Backend::cable);
    CHECK(!port->ready);
    devices.resume("obs:2");
    CHECK(port->ready && receiver.connect(2));
    Block mix;
    mix[0].fill(.5f);
    mix[1].fill(-.4f);
    port->write(mix, 240);
    obslink::Audio rx{};
    uint64_t stamp{};
    CHECK(receiver.receive(rx, stamp));
    CHECK(rx[0].left == .5f && rx[239].right == -.4f);
    CHECK(!receiver.receive(rx, stamp));
    panic = true;
    port->write(mix, 240);
    CHECK(receiver.receive(rx, stamp) && rx[0].left == 0 && rx[239].right == 0);
    panic = false;
    Node mic;
    mic.kind = Kind::destination;
    mic.device = "mic:1";
    graph.nodes.push_back(mic);
    auto virtualMic = devices.bind(mic.device, mic.kind);
    devices.activate(graph, Backend::none);
    CHECK(port->ready && !virtualMic->ready);
    bool blocked = false;
    try {
        devices.resume(mic.device);
    } catch (const GraphError&) {
        blocked = true;
    }
    CHECK(blocked && !virtualMic->ready);
    const auto status = devices.status();
    CHECK(status["devices"].size() == 4);
    for (const auto& row : *status["devices"].getArray()) CHECK(str(row["id"]).starts_with("obs:"));
    const auto noBackend = devices.startupState();
    devices.hold("obs:2");
    CHECK(devices.restore(noBackend) && port->ready);
    devices.activate(graph, Backend::cable);
    CHECK(port->ready && !virtualMic->ready);
    for (int packet = 0; packet < 15; ++packet) port->write(mix, 240);
    CHECK(receiver.receive(rx, stamp) && !receiver.receive(rx, stamp)); // stale backlog
    port->write(mix, 240);
    devices.activate(graph, Backend::banana);
    CHECK(!port->ready && !receiver.receive(rx, stamp));
    devices.resume("obs:2");
    for (int packet = 0; packet < 10; ++packet) port->write(mix, 240);
    for (int packet = 0; packet < 10; ++packet) CHECK(receiver.receive(rx, stamp)); // discovery latency
    CHECK(!receiver.receive(rx, stamp));
    const auto running = devices.startupState();
    devices.hold("obs:2");
    const auto held = devices.startupState();
    devices.restore(held);
    CHECK(!port->ready);
    devices.restore(running);
    CHECK(port->ready);
    devices.hold("obs:2");
    devices.activate(graph, Backend::cable);
    devices.restore(running);
    CHECK(!port->ready);
    port->write(mix, 240);
    CHECK(!receiver.receive(rx, stamp));
    devices.stopAll();
    CHECK(!port->ready);
    std::cout << "OBS sending, backend switch, explicit resume and hold passed\n";
}
} // namespace
int wmain(int argc, wchar_t** argv) {
    CHECK(SetEnvironmentVariableW(L"KOTOA_OBS_TEST_ID", std::to_wstring(obslink::nowNs()).c_str()));
    juce::ScopedJuceInitialiser_GUI init;
    CHECK(argc == 2);
    endpoints();
    instances();
    remote(argv[1]);
    banana(48000, 512);
    banana(44100, 512);
    banana(48000, 256);
    banana(48000, 1024);
    banana(44100, 2048);
    banana(48000, 128);
    simultaneousOutputs();
    link();
}
