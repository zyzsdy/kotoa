// SPDX-License-Identifier: AGPL-3.0-only
// No implicit live mode. With --self-test the exact same measurement is made
// against eight in-memory driver channels, without COM or device access.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include "Timing.h"
#include "Channel.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;
using namespace kotoa::transport;
namespace {
constexpr unsigned inputs = 2 * ports;
constexpr int cycles = 400;
constexpr int warmup = 80;
constexpr int disconnect = 300;
constexpr int settle = 60;
constexpr int window = 2400;
constexpr double pi = std::numbers::pi;
using Bank = std::array<std::array<double, quantum>, inputs>;
Bank sine, cosine;

void makeWaves() {
    for (unsigned i = 0; i < inputs; ++i)
        for (unsigned j = 0; j < quantum; ++j) {
            const double phase = 2 * pi * (i + 2) * j / quantum;
            sine[i][j] = std::sin(phase);
            cosine[i][j] = std::cos(phase);
        }
}
Frame stimulus(unsigned pair, unsigned sample) {
    return {short(1024 * sine[2 * pair][sample % quantum]),
            short(1024 * sine[2 * pair + 1][sample % quantum])};
}
// Each virtual mic must receive the NEXT playback pair. A fixed Play N -> Mic N
// loopback or a wrong channel order must fail this test.
void patch(Packet& packet) {
    for (unsigned i = 0; i < ports; ++i) std::copy_n(packet.play[(i + 1) % ports], quantum, packet.mic[i]);
}

struct Analyzer {
    double real[inputs]{}, imag[inputs]{}, power[inputs]{}, silence = 0;
    int samples = 0, windows = 0, silentCount = 0;
    void feed(short value, int cycle) {
        if (cycle >= disconnect + settle) {
            silence = std::max(silence, std::abs(value / 32768.));
            ++silentCount;
            return;
        }
        if (cycle < warmup || cycle >= disconnect) return;
        for (unsigned i = 0; i < inputs; ++i) {
            real[i] += value / 32768. * sine[i][samples % quantum];
            imag[i] += value / 32768. * cosine[i][samples % quantum];
        }
        if (++samples != window) return;
        for (unsigned i = 0; i < inputs; ++i) {
            power[i] += 4 * (real[i] * real[i] + imag[i] * imag[i]) / (window * window);
            real[i] = imag[i] = 0;
        }
        ++windows;
        samples = 0;
    }
    bool good(unsigned expected) const {
        if (windows < 8 || silentCount < 2000) return false;
        const auto level = std::sqrt(power[expected] / windows);
        double other = 0;
        for (unsigned i = 0; i < inputs; ++i)
            if (expected != i) other = std::max(other, std::sqrt(power[i] / windows));
        std::cout << " expected Play " << expected / 2 + 1 << " " << (expected % 2 ? "R" : "L")
                  << " amplitude " << level << ", max unrelated " << other << ", after close " << silence
                  << "\n";
        return level > .002 && other < level * .1 && silence < .0001;
    }
};
struct Measurements {
    Analyzer lines[inputs];
    void receive(unsigned id, Frame sample, int cycle) {
        lines[2 * id].feed(sample.left, cycle);
        lines[2 * id + 1].feed(sample.right, cycle);
    }
    bool report() const {
        bool result = true;
        for (unsigned i = 0; i < inputs; ++i) {
            std::cout << "Mic " << i / 2 + 1 << " " << (i % 2 ? "R" : "L");
            if (!lines[i].good((i + 2) % inputs)) result = false;
        }
        return result;
    }
};

bool simulated(bool injectError) {
    Measurements result;
    std::array<Channel, inputs> lines{};
    Packet packet{version, 255};
    for (auto& line : lines) line.setActive(true);
    for (int t = 0; t < cycles; ++t) {
        for (unsigned i = 0; i < ports; ++i)
            for (unsigned j = 0; j < quantum; ++j) lines[i].playback(stimulus(i, j));
        if (t == disconnect)
            for (auto& line : lines) line.disconnect();
        if (t < disconnect) {
            packet.drops = packet.running = 0;
            for (unsigned i = 0; i < inputs; ++i) lines[i].transfer(packet, i, (t + 1) * 50000ull);
            if (packet.running != 255) return false;
            patch(packet);
            if (injectError)
                for (auto& sample : packet.mic[0]) std::swap(sample.left, sample.right);
        }
        for (unsigned i = 0; i < ports; ++i)
            for (unsigned j = 0; j < quantum; ++j) result.receive(i, lines[ports + i].capture(), t);
    }
    return result.report();
}

void check(HRESULT status) {
    if (FAILED(status)) throw status;
}
std::wstring property(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT v{};
    std::wstring text;
    if (SUCCEEDED(store->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal) text = v.pwszVal;
    PropVariantClear(&v);
    return text;
}

struct Stream {
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> reader;
    ComPtr<IAudioRenderClient> writer;
    unsigned size = 0, position = 0;
    ~Stream() {
        if (client) client->Stop();
    }
    void prepare(bool capture) {
        check(device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                               reinterpret_cast<void**>(client.GetAddressOf())));
        WAVEFORMATEX pcm{WAVE_FORMAT_PCM, 2, rate, rate * 4, 4, 16, 0};
        const DWORD flags = AUDCLNT_STREAMFLAGS_NOPERSIST | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM;
        check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 400000, 0, &pcm, nullptr));
        check(client->GetBufferSize(&size));
        if (capture)
            check(client->GetService(IID_PPV_ARGS(&reader)));
        else
            check(client->GetService(IID_PPV_ARGS(&writer)));
    }
    void render(unsigned id) {
        UINT32 pending;
        check(client->GetCurrentPadding(&pending));
        if (pending >= size) return;
        const UINT32 count = size - pending;
        BYTE* bytes = nullptr;
        check(writer->GetBuffer(count, &bytes));
        auto* data = reinterpret_cast<Frame*>(bytes);
        for (unsigned i = 0; i < count; ++i) data[i] = stimulus(id, position++);
        check(writer->ReleaseBuffer(count, 0));
    }
    void capture(unsigned id, int cycle, Measurements& result) {
        UINT32 next;
        check(reader->GetNextPacketSize(&next));
        while (next) {
            BYTE* bytes = nullptr;
            UINT32 count;
            DWORD flags;
            check(reader->GetBuffer(&bytes, &count, &flags, nullptr, nullptr));
            const auto* data = reinterpret_cast<const Frame*>(bytes);
            for (unsigned i = 0; i < count; ++i)
                result.receive(id, !data || flags & AUDCLNT_BUFFERFLAGS_SILENT ? Frame{} : data[i], cycle);
            check(reader->ReleaseBuffer(count));
            check(reader->GetNextPacketSize(&next));
        }
    }
};

void findPool(Stream (&streams)[inputs]) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&enumerator)));
    for (unsigned direction = 0; direction < 2; ++direction) {
        ComPtr<IMMDeviceCollection> devices;
        check(enumerator->EnumAudioEndpoints(direction ? eCapture : eRender, DEVICE_STATE_ACTIVE, &devices));
        UINT count = 0;
        check(devices->GetCount(&count));
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> properties;
            check(devices->Item(i, &device));
            check(device->OpenPropertyStore(STGM_READ, &properties));
            const auto name = property(properties.Get(), PKEY_Device_FriendlyName);
            const auto adapter = property(properties.Get(), PKEY_DeviceInterface_FriendlyName);
            if (!adapter.starts_with(L"Kotoa ") && name.find(L"(Kotoa Virtual Audio)") == std::wstring::npos)
                continue;
            for (unsigned j = 0; j < ports; ++j) {
                const auto label = (direction ? L"Kotoa Mic " : L"Kotoa Play ") + std::to_wstring(j + 1);
                if (name != label && !name.starts_with(label + L" (")) continue;
                auto& slot = streams[direction * ports + j];
                if (slot.device) throw std::runtime_error("ambiguous endpoint identity");
                slot.device = device;
            }
        }
    }
    for (auto& stream : streams)
        if (!stream.device)
            throw std::runtime_error(
                "expected four Kotoa Play and four Kotoa Mic endpoints with the original names");
}

bool live() {
    WCHAR path[512]{};
    if (!QueryDosDeviceW(L"KotoaAudioBridge", path, 512) || wcscmp(path, L"\\Device\\KotoaAudioBridge"))
        throw std::runtime_error("the Kotoa bridge is not present");
    Stream streams[inputs];
    findPool(streams);
    kotoa::Handle bridge(CreateFileW(L"\\\\.\\KotoaAudioBridge", GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (bridge.value == INVALID_HANDLE_VALUE)
        throw std::runtime_error("bridge busy - close Kotoa before the VM test");
    for (unsigned i = 0; i < inputs; ++i) streams[i].prepare(i >= ports);
    for (unsigned i = 0; i < ports; ++i) streams[i].render(i);
    for (auto& stream : streams) check(stream.client->Start());
    Measurements result;
    kotoa::PeriodicClock timer;
    kotoa::AudioPriority priority;
    if (!timer.start()) throw std::runtime_error("timer unavailable");
    Packet packet{version, 255};
    bool simultaneous = false;
    for (int t = 0; t < cycles; ++t) {
        if (!timer.wait()) throw std::runtime_error("timer stalled");
        for (unsigned i = 0; i < ports; ++i) streams[i].render(i);
        if (t == disconnect) {
            CloseHandle(bridge.value);
            bridge.value = nullptr;
        }
        if (t < disconnect) {
            DWORD bytes = 0;
            if (!DeviceIoControl(bridge, exchange, &packet, sizeof(packet), &packet, sizeof(packet), &bytes,
                                 nullptr) ||
                bytes != sizeof(packet) || packet.protocol != version)
                throw std::runtime_error("driver exchange failed");
            if (packet.running == 255) simultaneous = true;
            patch(packet);
        }
        for (unsigned i = 0; i < ports; ++i) streams[i + ports].capture(i, t, result);
    }
    std::cout << "eight active " << simultaneous << ", driver drops " << packet.drops << "\n";
    return result.report() && simultaneous;
}
} // namespace

int main(int argc, char** argv) {
    makeWaves();
    if (argc == 2 && std::string(argv[1]) == "--self-test") {
        std::cout << "Simulated positive control\n";
        if (!simulated(false)) return 1;
        std::cout << "Simulated swapped pair, rejection expected\n";
        return simulated(true) ? 1 : 0;
    }
    if (argc != 2 || std::string(argv[1]) != "--in-isolated-vm") {
        std::cout
            << "Use --self-test offline, or --in-isolated-vm only on a dedicated driver test machine.\n";
        return 2;
    }
    const auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init)) return 2;
    bool passed = false;
    try {
        passed = live();
    } catch (HRESULT status) {
        std::cerr << "WASAPI error 0x" << std::hex << unsigned(status) << "\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
    }
    CoUninitialize();
    return passed ? 0 : 1;
}
