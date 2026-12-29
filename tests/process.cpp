// SPDX-License-Identifier: AGPL-3.0-only
#include "Devices.h"
#include "Timing.h"
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <iostream>
#include <numbers>

using namespace kotoa;
using Microsoft::WRL::ComPtr;
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "failed: " #x " line " << __LINE__ << "\n";                                         \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

// Only runs with an explicit endpoint supplied by the operator. Synthetic
// signal below -110 dBFS, no shared system mix, default device or mic.
int render(const wchar_t* endpointName) {
    Id key;
    for (const auto& d : Devices::enumerate())
        if (d.kind == Kind::destination && d.name == Text(endpointName)) {
            CHECK(key.empty());
            key = d.id.substr(7);
        }
    CHECK(!key.empty());
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    CHECK(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(&enumerator))));
    CHECK(SUCCEEDED(enumerator->GetDevice(Text(key).toWideCharPointer(), &device)));
    CHECK(SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                     reinterpret_cast<void**>(client.GetAddressOf()))));
    WAVEFORMATEX fmt{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 384000, 8, 32, 0};
    CHECK(SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                       AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_NOPERSIST,
                                       500000, 0, &fmt, nullptr)));
    ComPtr<IAudioRenderClient> output;
    UINT32 buffer{};
    CHECK(SUCCEEDED(client->GetService(IID_PPV_ARGS(&output))));
    CHECK(SUCCEEDED(client->GetBufferSize(&buffer)));
    CHECK(SUCCEEDED(client->Start()));
    unsigned phase = 0;
    auto end = GetTickCount64() + 5000;
    while (GetTickCount64() < end) {
        UINT32 padding{};
        CHECK(SUCCEEDED(client->GetCurrentPadding(&padding)));
        const auto n = buffer - padding;
        if (n) {
            BYTE* data{};
            CHECK(SUCCEEDED(output->GetBuffer(n, &data)));
            auto* samples = reinterpret_cast<float*>(data);
            for (unsigned i = 0; i < n; ++i) {
                const float v = 0.000002f * float(std::sin(2 * std::numbers::pi * 997 * phase++ / 48000.));
                samples[i * 2] = v;
                samples[i * 2 + 1] = -v;
            }
            CHECK(SUCCEEDED(output->ReleaseBuffer(n, 0)));
        }
        Sleep(5);
    }
    client->Stop();
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    juce::ScopedJuceInitialiser_GUI init;
    if (argc == 3 && Text(argv[1]) == "--render") return render(argv[2]);
    CHECK(argc == 3 && Text(argv[1]) == "--test-app");
    CHECK(supportsAppAudio());
    const auto exe = File::getSpecialLocation(File::currentExecutableFile)
                         .getParentDirectory()
                         .getChildFile("test_player.exe");
    std::wstring command =
        L"\"" + std::wstring(exe.getFullPathName().toWideCharPointer()) + L"\" --render \"" + argv[2] + L"\"";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION child{};
    CHECK(CreateProcessW(exe.getFullPathName().toWideCharPointer(), command.data(), nullptr, nullptr, FALSE,
                         CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child));
    Handle process(child.hProcess), thread(child.hThread);
    const auto app = describeApp(child.dwProcessId);
    CHECK(app.created && app.pid == child.dwProcessId);
    std::atomic<bool> panic{};
    Devices devices(panic);
    const Id id = "process:" + Text(app.image.c_str()).toLowerCase().toStdString();
    bool found = false;
    for (int i = 0; i < 18 && !found; ++i) {
        Sleep(80);
        devices.refresh();
        auto rows = devices.status();
        for (auto& d : *rows["devices"].getArray())
            if (str(d["id"]) == id && int(d["pid"]) == int(app.pid)) found = true;
    }
    CHECK(found);
    auto port = devices.bind(id, Kind::source);
    Graph graph;
    Node node{};
    node.device = id;
    node.kind = Kind::source;
    graph.nodes.push_back(node);
    devices.activate(graph, Backend::cable);
    CHECK(!port->ready);
    devices.resume(id);
    PeriodicClock clock;
    CHECK(clock.start());
    double sum{}, stereoError{}, sine{}, cosine{};
    int count{}, badWindows{};
    double windowSine{}, windowCosine{}, windowEnergy{};
    Block b;
    for (int i = 0; i < 500 && clock.wait(); ++i) {
        if (port->failed) {
            std::cerr << "Process loopback HR=0x" << std::hex << port->code.load() << "\n";
            return 1;
        }
        if (!port->ready) continue;
        port->read(b, 240, i * 240);
        if (i < 100) continue;
        for (int j = 0; j < 240; ++j) {
            const double v = b[0][j], e = v + b[1][j];
            const double phase = 2 * std::numbers::pi * 997 * count++ / 48000.;
            sum += v * v;
            stereoError += e * e;
            sine += v * std::sin(phase);
            cosine += v * std::cos(phase);
            windowSine += v * std::sin(phase);
            windowCosine += v * std::cos(phase);
            windowEnergy += v * v;
            if (count % 2400 == 0) {
                const auto fraction = 2 * (windowSine * windowSine + windowCosine * windowCosine) /
                                      std::max(1.e-30, windowEnergy * 2400);
                if (fraction < .93) ++badWindows;
                if (count % 12000 == 0)
                    std::cout << "50ms tone fraction=" << fraction
                              << " phase=" << std::atan2(windowCosine, windowSine)
                              << " fill=" << port->fifo.fill() << " ppm=" << port->fifo.correction.load()
                              << "\n";
                windowSine = windowCosine = windowEnergy = 0;
            }
        }
    }
    std::cout << "process capture frames=" << count << " rms=" << std::sqrt(sum / std::max(1, count))
              << " antiPhaseError=" << stereoError
              << " toneFraction=" << 2 * (sine * sine + cosine * cosine) / std::max(1.e-30, sum * count)
              << " errors=" << port->fifo.errors.load() << "\n";
    CHECK(count > 48000 && sum > 1.e-11 && stereoError < sum * .001);
    CHECK(badWindows < 3 && port->fifo.errors == 0);
    // Continue consuming until the test player closes. Blocking here with
    // the stream still running would create a false FIFO overflow.
    for (int i = 0; i < 1200 && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; ++i) {
        CHECK(clock.wait());
        if (port->ready) port->read(b, 240, (500ull + i) * 240);
    }
    CHECK(WaitForSingleObject(process, 6000) == WAIT_OBJECT_0);
    Sleep(150);
    CHECK(!port->ready);
    devices.refresh();
    CHECK(port->disconnected);
    return 0;
}
