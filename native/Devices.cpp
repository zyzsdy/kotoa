// SPDX-License-Identifier: AGPL-3.0-only
#include "Devices.h"
#include "Timing.h"
#include "Banana.h"
#include "Wasapi.h"
#include <audioclient.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <cstring>

namespace kotoa {
using Microsoft::WRL::ComPtr;
using Pair = ClockFifo::Pair;
namespace {
constexpr auto block = transport::quantum;
Id virtualId(int i) {
    return std::string(i < 4 ? "play:" : "mic:") + char('1' + (i % 4));
}
Kind direction(int i) {
    return i < 4 ? Kind::source : Kind::destination;
}
Text kindName(Kind kind) {
    return kind == Kind::source ? "source" : "destination";
}
Id prefix(Kind kind) {
    return kind == Kind::source ? "capture:" : "render:";
}
void checked(HRESULT hr) {
    if (FAILED(hr)) throw hr;
}
Text property(IPropertyStore* store, const PROPERTYKEY& key) {
    PROPVARIANT value{};
    Text text;
    if (SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_LPWSTR) text = Text(value.pwszVal);
    PropVariantClear(&value);
    return text;
}
DeviceFormat deviceFormat(IPropertyStore* store) {
    // Enumeration can inspect the endpoint without activating an audio client.
    PROPVARIANT value{};
    DeviceFormat format;
    if (SUCCEEDED(store->GetValue(PKEY_AudioEngine_DeviceFormat, &value)) && value.vt == VT_BLOB)
        format = DeviceFormat::fromBlob(value.blob.pBlobData, value.blob.cbSize);
    PropVariantClear(&value);
    return format;
}
EndpointRole endpointRole(IPropertyStore* store, Kind kind, const Text& name) {
    return classifyEndpoint(kind, property(store, PKEY_AudioEndpoint_Association),
                            property(store, PKEY_DeviceInterface_FriendlyName),
                            property(store, PKEY_Device_DeviceDesc), name);
}
struct ComThread {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComThread() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};
} // namespace

DeviceFormat DeviceFormat::fromBlob(const void* data, std::size_t bytes) noexcept {
    WAVEFORMATEX format{};
    if (!data || bytes < sizeof(format)) return {};
    std::memcpy(&format, data, sizeof(format));
    if (sizeof(format) + format.cbSize > bytes || !format.nChannels || !format.nSamplesPerSec) return {};
    return {format.nSamplesPerSec, format.nChannels};
}

EndpointRole classifyEndpoint(Kind kind, const Text& association, const Text& adapter,
                              const Text& description, const Text& name) {
    // Some endpoints publish a generic association. Use the adapter and
    // pin name together in that case. Never bind a lookalike by name alone.
    if (adapter.startsWithIgnoreCase("VB-Audio Voicemeeter ")) return EndpointRole::voicemeeter;
    const bool cable = adapter.equalsIgnoreCase("VB-Audio Virtual Cable");
    if (kind == Kind::destination) {
        if (association.equalsIgnoreCase("{B961F7FD-8C2D-4378-9DA3-5A3A89511B75}"))
            return EndpointRole::cableOther;
        if (association.equalsIgnoreCase("{B961F7FD-8C2D-4378-9DA3-5A3A89511B74}") ||
            (cable && (description.equalsIgnoreCase("CABLE Input") ||
                       (!description.equalsIgnoreCase("CABLE In 16 Ch") &&
                        name.equalsIgnoreCase("CABLE Input (VB-Audio Virtual Cable)")))))
            return EndpointRole::cableSend;
    }
    if (cable || association.equalsIgnoreCase("{B961F7FC-8C2D-4378-9DA3-5A3A89511B74}"))
        return EndpointRole::cableOther;
    return EndpointRole::regular;
}

std::vector<HardwareInfo> Devices::enumerate() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    std::vector<HardwareInfo> result;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&enumerator))))
        return {};
    for (auto kind : {Kind::source, Kind::destination}) {
        ComPtr<IMMDeviceCollection> devices;
        if (FAILED(enumerator->EnumAudioEndpoints(kind == Kind::source ? eCapture : eRender,
                                                  DEVICE_STATE_ACTIVE, &devices)))
            continue;
        ComPtr<IMMDevice> preferred;
        enumerator->GetDefaultAudioEndpoint(kind == Kind::source ? eCapture : eRender, eConsole, &preferred);
        LPWSTR preferredId = nullptr;
        if (preferred) preferred->GetId(&preferredId);
        const Id defaultId = preferredId ? prefix(kind) + Text(preferredId).toStdString() : "";
        CoTaskMemFree(preferredId);
        UINT count = 0;
        if (FAILED(devices->GetCount(&count))) continue;
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> properties;
            LPWSTR endpoint = nullptr;
            if (FAILED(devices->Item(i, &device)) ||
                FAILED(device->OpenPropertyStore(STGM_READ, &properties)) || FAILED(device->GetId(&endpoint)))
                continue;
            Id id = prefix(kind) + Text(endpoint).toStdString();
            CoTaskMemFree(endpoint);
            PROPVARIANT value{};
            if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR) {
                Text name(value.pwszVal);
                if (!name.containsIgnoreCase("Kotoa Play ") && !name.containsIgnoreCase("Kotoa Mic "))
                    result.push_back({id, kind, name, endpointRole(properties.Get(), kind, name), 0, 0, false,
                                      id == defaultId, deviceFormat(properties.Get())});
            }
            PropVariantClear(&value);
        }
    }
    return result;
}

Port::Port(Id key, Kind type, std::atomic<bool>& emergency, RenderClock* clock)
    : id(std::move(key)), kind(type), renderClock(clock), fifo(clock ? &clock->renderFrames : nullptr),
      panic(emergency) {
    for (int i = 0; i < 8; ++i)
        if (virtualId(i) == id) index = i;
    for (int i = 1; i <= int(obslink::buses); ++i)
        if (id == "obs:" + std::to_string(i)) obsBus = i;
    if (obsBus) publisher = std::make_unique<obslink::Publisher>();
    ready = false;
}

Port::~Port() {
    shutdown();
}

void Port::read(Block& input, int n, std::uint64_t) noexcept {
    if (isAsio()) {
        if (asioBlock)
            for (int c = 0; c < 2; ++c) std::copy_n((*asioBlock)[c].data(), n, input[c].data());
        else
            input.clear(n);
        return;
    }
    if (flushInput.exchange(false)) fifo.discard();
    Pair frames[maxBlock];
    fifo.take(frames, n, double(inputRate.load(std::memory_order_relaxed)) / clockRate);
    for (int i = 0; i < n; ++i) {
        input[0][i] = frames[i].l;
        input[1][i] = frames[i].r;
    }
}

void Port::write(const Block& output, int n) noexcept {
    if (!ready) return;
    if (isAsio()) {
        if (asioBlock)
            for (int c = 0; c < 2; ++c) std::copy_n(output[c].data(), n, (*asioBlock)[c].data());
        return;
    }
    // Do not queue speech while Banana is launching, or while a driver
    // microphone has no consumer. The first active callback starts fresh.
    if (isVirtual() && !running) return;
    if (publisher) {
        static_assert(block == obslink::frames);
        // ASIO periods need not be multiples of the OBS transport quantum.
        const auto generation = connection.load();
        if (obsConnection != generation) {
            obsConnection = generation;
            obsFill = 0;
        }
        for (int offset = 0; offset < n;) {
            const int count = std::min(n - offset, int(block) - obsFill);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < count; ++i)
                    obsPacket[c][obsFill + i] = std::clamp(output[c][offset + i], -1.f, 1.f);
            obsFill += count;
            offset += count;
            if (panic) obsPacket.clear(obsFill);
            if (obsFill == block) {
                if (ready && connection == generation)
                    publisher->send(obsPacket[0].data(), obsPacket[1].data());
                obsFill = 0;
            }
        }
        return;
    }
    Pair frames[maxBlock];
    for (int i = 0; i < n; ++i) {
        frames[i].l = std::clamp(output[0][i], -1.f, 1.f);
        frames[i].r = std::clamp(output[1][i], -1.f, 1.f);
    }
    fifo.push(frames, n);
}
void Port::shutdown() {
    ready = false;
    ++connection;
    if (publisher) publisher->stop();
    flushInput = true;
    flushOutput = true;
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
    running = opening = false;
    ready = false;
    mixFormat = DeviceFormat{};
    periodFrames = streamBits = 0;
    floatingPoint = false;
    streamLatencyUs = -1;
}
void Port::resume(HardwareInfo target) {
    if (opening || ready) return;
    shutdown();
    startupError.clear();
    disconnected = false;
    failed = false;
    code = 0;
    initialGap = 0;
    fifo.errors = 0;
    fifo.overruns = 0;
    fifo.underruns = 0;
    fifo.discontinuities = 0;
    appPid = target.pid;
    appBirth = target.created;
    boundEndpoint = target.id;
    if (isAsio()) {
        opening = true;
        return;
    }
    if (obsBus) {
        if (!publisher->start(obsBus)) throw GraphError("OBS 通道已被占用或无法创建共享缓冲");
        ready = running = true;
        return;
    }
    if (isVirtual() && target.id.empty()) {
        ready = true;
        return;
    }
    opening = true;
    worker = std::jthread([this, target = std::move(target)](std::stop_token stop) {
        ComThread com;
        try {
            checked(com.hr);
            wasapi(stop, target);
        } catch (HRESULT hr) {
            code = unsigned(hr);
            failed = true;
        } catch (...) {
            code = unsigned(E_FAIL);
            failed = true;
        }
        ready = running = opening = false;
    });
}

void Port::wasapi(std::stop_token stop, const HardwareInfo& target) {
    const bool capture = kind == Kind::source;
    ComPtr<IAudioClient> client;
    Handle process(target.pid
                       ? OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, target.pid)
                       : nullptr);
    DeviceFormat actual{clockRate, 2}; // Process loopback always requests stereo.
    unsigned period = clockRate / 100; // fallback for process loopback
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                  AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (isApp()) {
        if (!capture || !process.value || !target.created ||
            describeApp(target.pid).created != target.created)
            throw HRESULT(AUDCLNT_E_DEVICE_INVALIDATED);
        checked(activateApp(target.pid, client.GetAddressOf(), stop));
        flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    } else {
        ComPtr<IMMDeviceEnumerator> enumerator;
        checked(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&enumerator)));
        const auto name = Text((target.id.empty() ? id : target.id).substr(prefix(kind).size()));
        ComPtr<IMMDevice> device;
        // Bind only to the exact saved endpoint. Never ask for the system default.
        checked(enumerator->GetDevice(name.toWideCharPointer(), &device));
        ComPtr<IMMEndpoint> endpoint;
        checked(device.As(&endpoint));
        EDataFlow flow;
        checked(endpoint->GetDataFlow(&flow));
        if (flow != (capture ? eCapture : eRender)) throw HRESULT(E_INVALIDARG);
        if (isVirtual()) {
            ComPtr<IPropertyStore> properties;
            checked(device->OpenPropertyStore(STGM_READ, &properties));
            if (endpointRole(properties.Get(), kind, property(properties.Get(), PKEY_Device_FriendlyName)) !=
                EndpointRole::cableSend)
                throw HRESULT(AUDCLNT_E_DEVICE_INVALIDATED);
        }
        const auto activate = [&](IAudioClient** out) {
            return device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                    reinterpret_cast<void**>(out));
        };
        if (exclusiveMs >= 0) {
            if (isVirtual() || !target.canUseExclusive() || target.id != id || target.kind != kind)
                throw HRESULT(E_INVALIDARG);
            return runExclusiveWasapi(*this, stop, target.format.channels, activate);
        }
        checked(activate(client.GetAddressOf()));
        WAVEFORMATEX* mix = nullptr;
        checked(client->GetMixFormat(&mix));
        actual = {mix->nSamplesPerSec, mix->nChannels};
        CoTaskMemFree(mix);
        if (!actual.known()) throw HRESULT(AUDCLNT_E_UNSUPPORTED_FORMAT);
        mixFormat = actual;
        REFERENCE_TIME duration{};
        if (SUCCEEDED(client->GetDevicePeriod(&duration, nullptr)) && duration > 0 && duration <= 1000000)
            period = unsigned((duration * clockRate + 9999999) / 10000000);
        flags |= AUDCLNT_STREAMFLAGS_NOPERSIST;
    }
    const WORD channels = WORD(actual.clientChannels());
    WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, channels, clockRate, DWORD(clockRate * channels * 4),
                        WORD(channels * 4),     32,       0};
    Handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!event.value) throw HRESULT(E_FAIL);
    checked(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, isApp() ? 0 : 300000, 0, &format, nullptr));
    checked(client->SetEventHandle(event));
    UINT32 size;
    checked(client->GetBufferSize(&size));
    if (size > 8192 || !size) throw HRESULT(E_FAIL);
    ComPtr<IAudioCaptureClient> reader;
    ComPtr<IAudioRenderClient> writer;
    if (capture)
        checked(client->GetService(IID_PPV_ARGS(&reader)));
    else {
        checked(client->GetService(IID_PPV_ARGS(&writer)));
        fifo.discard();
    }
    AudioPriority priority;
    fifo.setPeriod(period);
    bool first = true;
    if (stop.stop_requested()) return;
    checked(client->Start());
    ready = running = true;
    opening = false;
    unsigned timeouts = 0;
    Pair frames[block];
    while (!stop.stop_requested()) {
        HANDLE events[]{event, process};
        const auto wake = WaitForMultipleObjects(process.value ? 2 : 1, events, FALSE, 80);
        if (process.value && (wake == WAIT_OBJECT_0 + 1 || WaitForSingleObject(process, 0) != WAIT_TIMEOUT))
            throw HRESULT(AUDCLNT_E_DEVICE_INVALIDATED);
        if (wake != WAIT_OBJECT_0) {
            if (process.value && wake == WAIT_TIMEOUT) continue; // Paused application
            if (++timeouts >= 20) throw HRESULT(AUDCLNT_E_DEVICE_INVALIDATED);
            continue;
        }
        timeouts = 0;
        if (capture) {
            UINT32 next;
            checked(reader->GetNextPacketSize(&next));
            while (next && !stop.stop_requested()) {
                BYTE* raw = nullptr;
                DWORD status = 0;
                UINT32 received{};
                const auto result = reader->GetBuffer(&raw, &received, &status, nullptr, nullptr);
                if (result == AUDCLNT_S_BUFFER_EMPTY) break;
                checked(result);
                const auto* data = reinterpret_cast<const float*>(raw);
                if (status & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) {
                    if (first)
                        ++initialGap;
                    else
                        fifo.markDiscontinuity();
                }
                if (first && received) {
                    fifo.setPeriod(std::max(period, received));
                    first = false;
                }
                for (UINT32 i = 0; i < received; i += block) {
                    const auto count = std::min(block, received - i);
                    for (unsigned j = 0; j < count; ++j) {
                        const auto k = (i + j) * channels;
                        frames[j] = (!data || status & AUDCLNT_BUFFERFLAGS_SILENT)
                                        ? Pair{}
                                        : actual.readClientFrame(data + k);
                    }
                    fifo.push(frames, count);
                }
                checked(reader->ReleaseBuffer(received));
                checked(reader->GetNextPacketSize(&next));
            }
        } else {
            UINT32 padding;
            checked(client->GetCurrentPadding(&padding));
            if (padding >= size) continue;
            const auto count = size - padding;
            BYTE* bytes = nullptr;
            checked(writer->GetBuffer(count, &bytes));
            const bool mute = !ready || panic;
            auto* samples = reinterpret_cast<float*>(bytes);
            if (mute)
                fifo.discard();
            else
                for (UINT32 i = 0; i < count; i += block) {
                    const auto len = std::min(block, count - i);
                    fifo.take(frames, len);
                    for (unsigned j = 0; j < len; ++j)
                        actual.writeClientFrame(samples + (i + j) * channels, frames[j]);
                }
            checked(writer->ReleaseBuffer(count, mute ? AUDCLNT_BUFFERFLAGS_SILENT : 0));
        }
    }
    client->Stop();
}

Devices::~Devices() {
    stopAll();
}
void Devices::closeBridge() {
    bridge.request_stop();
    if (bridge.joinable()) bridge.join();
    connected = false;
    launching = false;
    bridgeFailed = false;
    for (auto& p : virtuals)
        if (p) p->running = false;
}
void Devices::closeIdleBridge() {
    if (!bridge.joinable()) return;
    for (auto& p : virtuals)
        if (p && p->ready) return;
    closeBridge();
}
void Devices::stopAll() {
    holdAll();
    asio.shutdown();
    live = false;
}
void Devices::holdAll() {
    remembered.clear();
    for (auto& [id, port] : ports) port->ready = false;
    asio.stop();
    closeBridge();
    for (auto& [id, port] : ports) port->shutdown();
}
void Devices::holdAsio() {
    for (const auto& id : selected) {
        auto& port = *ports.at(id);
        if (port.isAsio() && (port.opening || port.ready)) port.shutdown();
    }
    asio.stop();
}
void Devices::hold(const Id& id) {
    if (!live || !selected.contains(id) || !ports.contains(id)) throw GraphError("设备尚未绑定");
    auto& port = ports.at(id);
    port->shutdown();
    port->failed = false;
    if (port->isAsio()) syncAsio();
    if (port->isVirtual() && backend != Backend::banana) closeIdleBridge();
}

std::shared_ptr<Port> Devices::bind(const Id& id, Kind kind) {
    if (id.size() > 2048) throw GraphError("无效的设备标识");
    if (auto it = ports.find(id); it != ports.end()) {
        if (it->second->kind != kind) throw GraphError("设备方向不匹配");
        return it->second;
    }
    auto port = std::make_shared<Port>(id, kind, panic, clock);
    if (port->isVirtual()) {
        if (kind != direction(port->index)) throw GraphError("虚拟声卡方向不匹配");
    } else if (port->obsBus) {
        if (kind != Kind::destination) throw GraphError("OBS 只能用作输出");
    } else if (port->isAsio()) {
        if (!validAsioId(id, kind)) throw GraphError("ASIO 驱动标识无效");
    } else if (port->isApp() || id == "unbound:process:1" || id == "unbound:process:2") {
        if (kind != Kind::source || id == "process:") throw GraphError("进程只能用作输入");
    } else if (id != (kind == Kind::source ? "unbound:input" : "unbound:output") &&
               !id.starts_with(prefix(kind)))
        throw GraphError("设备标识不匹配");
    ports.emplace(id, port);
    return port;
}

int Devices::exclusivePeriod(const Id& id) const {
    return selected.contains(id) ? ports.at(id)->exclusiveMs : -1;
}
bool Devices::configureWasapi(const WasapiPeriods& exclusive) {
    bool changed = false;
    for (const auto& id : selected) {
        if (!id.starts_with("capture:") && !id.starts_with("render:")) continue;
        auto& port = *ports.at(id);
        const auto it = exclusive.find(id);
        const int ms = it == exclusive.end() ? -1 : it->second;
        if (port.exclusiveMs == ms) continue;
        // Undo, scene recall and host edits can change a running binding.
        // Never transfer consent from shared to exclusive or vice versa.
        port.shutdown();
        port.exclusiveMs = ms;
        port.failed = false;
        port.startupError.clear();
        changed = true;
    }
    return changed;
}

void Devices::activate(const Graph& graph, Backend mode, const Id& scene, AsioConfig config,
                       const WasapiPeriods& exclusive) {
    std::set<Id> next;
    for (const auto& n : graph.nodes)
        if (n.kind != Kind::mixer) next.insert(n.device);

    const bool switching = live && scene != activeScene;
    if (switching && !activeScene.empty()) remembered.insert_or_assign(activeScene, connections());
    auto target = remembered.extract(scene);
    const Connections* recalled =
        !target.empty() && target.mapped().mode == mode ? &target.mapped() : nullptr;

    // Only a matching, previously confirmed binding can inherit a running
    // port. A new scene (including a copy) never inherits authorisation.
    for (const auto& id : selected) {
        auto& port = *ports.at(id);
        bool keep = next.contains(id);
        if (keep && switching) {
            keep = recalled && recalled->open.contains(id);
            if (keep) {
                const auto& binding = recalled->open.at(id);
                keep = binding.exclusiveMs == port.exclusiveMs && binding.endpoint == port.boundEndpoint &&
                       binding.pid == port.appPid && binding.created == port.appBirth &&
                       matches(id, binding, mode);
            }
        }
        if (mode != backend) {
            // Toggling virtual routing leaves unrelated streams alone. When
            // enabling it, release any WASAPI endpoint it now manages.
            if (port.isVirtual() || (!switching && mode != Backend::none && backend != Backend::none))
                keep = false;
            else if (backend == Backend::none &&
                     std::any_of(hardware.begin(), hardware.end(),
                                 [&](const auto& d) { return d.id == id && d.managed(mode); }))
                keep = false;
        }
        if (port.isAsio() && config != asioConfig) keep = false;
        if (!keep) port.shutdown();
    }
    asioConfig = config;
    if (!config.enabled) asio.stop(); // Cancel outstanding inspection or panel requests too.
    if (backend != mode) {
        closeBridge();
        backend = mode;
        bananaError = 0;
        for (auto& p : virtuals)
            if (p) {
                p->inputRate = clockRate;
                p->fifo.setPeriod(block);
                p->boundEndpoint.clear();
                p->disconnected = p->failed = false;
            }
    }
    if (backend != Backend::banana || !std::any_of(next.begin(), next.end(), [](const Id& id) {
            return id.starts_with("play:") || id.starts_with("mic:");
        }))
        closeIdleBridge();
    selected = std::move(next);
    configureWasapi(exclusive);
    activeScene = scene;
    live = true;
    if (recalled)
        reopen(*recalled);
    else
        syncAsio();
    // Keep ports referenced by a graph until its last audio block is retired.
    std::erase_if(ports, [&](const auto& item) {
        return !selected.contains(item.first) && item.second.use_count() == 1 && !item.second->isVirtual();
    });
}

const HardwareInfo* Devices::cable() const {
    const HardwareInfo* found = nullptr;
    for (const auto& d : hardware)
        if (d.role == EndpointRole::cableSend && d.kind == Kind::destination) {
            if (found) return nullptr;
            found = &d;
        }
    return found;
}

std::vector<HardwareInfo> appEndpoints(const std::vector<AppTarget>& apps,
                                       const std::vector<HardwareInfo>& previous,
                                       const std::set<Id>& selected) {
    std::vector<HardwareInfo> result;
    std::map<Id, unsigned> occurrences;
    for (const auto& app : apps) ++occurrences[Text(app.image.c_str()).toLowerCase().toStdString()];
    for (const auto& app : apps) {
        const Text path(app.image.c_str());
        const auto key = path.toLowerCase().toStdString();
        const Id base = "process:" + key;
        const Id instance = base + "|" + std::to_string(app.pid) + "-" + std::to_string(app.created);
        // Launching or closing a second instance must not interrupt an
        // existing binding, or silently divert it to another process.
        const bool incumbent = selected.contains(base) &&
                               std::any_of(previous.begin(), previous.end(), [&](const HardwareInfo& d) {
                                   return d.id == base && d.pid == app.pid && d.created == app.created;
                               });
        const Id& id =
            selected.contains(instance) || (occurrences.at(key) > 1 && !incumbent) ? instance : base;
        if (id.size() > 2048) continue;
        auto label = File(path).getFileName();
        if (occurrences.at(key) > 1) label += Text::fromUTF8(" · ") + Text(int(app.pid));
        result.push_back({id, Kind::source, label, EndpointRole::regular, app.pid, app.created, app.playing});
    }
    return result;
}

void Devices::refresh() {
    asio.refresh();
    auto physical = access.enumerate ? access.enumerate() : enumerate();
    hasBanana = bananaInstalled();
    auto apps = access.enumerate ? std::vector<AppTarget>{} : discoverApps();
    if (live) {
        for (const auto& [id, p] : ports) {
            if (!p->isApp() || !p->appPid || (!p->ready && !p->opening)) continue;
            // A minimized or paused background player can temporarily lose
            // both its window and its WASAPI session. Retain the original
            // process only while its verified creation time still matches.
            if (std::none_of(apps.begin(), apps.end(), [&](const auto& a) { return a.pid == p->appPid; })) {
                auto app = describeApp(p->appPid);
                if (app.pid && app.created == p->appBirth) apps.push_back(std::move(app));
            }
        }
    }
    auto appDevices = appEndpoints(apps, hardware, selected);
    hardware = std::move(physical);
    for (auto& d : appDevices) hardware.push_back(std::move(d));
    WCHAR path[512]{};
    installed = QueryDosDeviceW(L"KotoaAudioBridge", path, 512) != 0;
    if (!live) return;
    forgetDisconnected();
    for (auto& [id, port] : ports) {
        if (!selected.contains(id)) continue;
        if (port->obsBus || (port->isVirtual() && backend != Backend::cable)) continue;
        const bool online = port->isAsio() ? asio.available(id)
                            : port->isVirtual()
                                ? (port->index == 4 && cable() &&
                                   (port->boundEndpoint.empty() || port->boundEndpoint == cable()->id))
                                : std::any_of(hardware.begin(), hardware.end(), [&](auto& d) {
                                      return id == d.id && !d.managed(backend) &&
                                             (!d.pid || !port->appPid ||
                                              (d.pid == port->appPid && d.created == port->appBirth));
                                  });
        if (!online && !id.starts_with("unbound:")) {
            if (port->ready || port->opening || port->failed) port->shutdown();
            port->failed = false;
            port->disconnected = true;
        }
    }
    syncAsio();
    const bool missing =
        (backend == Backend::native && !installed) || (backend == Backend::banana && !hasBanana);
    if (bridgeFailed.exchange(false) || missing) {
        closeBridge();
        for (auto& p : virtuals)
            if (p) {
                p->shutdown();
                if (missing) {
                    p->failed = false;
                    p->disconnected = true;
                }
            }
    }
}

void Devices::syncAsio() {
    std::vector<std::shared_ptr<Port>> active;
    for (const auto& id : selected) {
        const auto& p = ports.at(id);
        if (p->isAsio() && (p->opening || p->ready)) active.push_back(p);
    }
    asio.sync(active, asioConfig);
}
bool Devices::pollAsio() {
    if (!asio.poll()) return false;
    // A lost clock or failed stream invalidates earlier authorisations
    // for the same interface, including those in dormant scenes.
    if (const auto id = asio.failedDriver(); !id.empty())
        for (auto& [scene, saved] : remembered)
            std::erase_if(saved.open, [&](const auto& item) {
                return item.first.starts_with("asio:") && asioDriverId(item.first) == id;
            });
    forgetDisconnected();
    return true;
}

// Some interfaces require duplex activation. Validate every requested
// endpoint before staging anything, then submit exactly one channel mask.
void Devices::resumeAsio(const std::vector<Id>& ids) {
    if (!asioConfig.enabled && !ids.empty()) throw GraphError("当前场景已关闭 ASIO");
    for (const auto& id : ids) {
        if (!live || !selected.contains(id) || !ports.at(id)->isAsio()) throw GraphError("设备尚未绑定");
        if (!asio.available(id)) throw GraphError("ASIO 通道已变化，请重新绑定");
    }
    std::vector<Port*> staged;
    staged.reserve(ids.size());
    try {
        for (const auto& id : ids) {
            auto& port = *ports.at(id);
            if (port.opening || port.ready) continue;
            port.resume({id, port.kind});
            staged.push_back(&port);
        }
        syncAsio();
    } catch (...) {
        for (auto* port : staged) port->shutdown();
        throw;
    }
}

void Devices::resume(const Id& id) {
    if (!live || !selected.contains(id) || !ports.contains(id)) throw GraphError("设备尚未绑定");
    auto& port = ports.at(id);
    if (port->opening || port->ready) return;
    if (port->isAsio()) {
        resumeAsio({id});
    } else if (port->obsBus) {
        port->resume();
    } else if (!port->isVirtual()) {
        auto it = std::find_if(hardware.begin(), hardware.end(), [&](auto& d) { return d.id == id; });
        if (it == hardware.end()) throw GraphError("设备或进程已断开");
        if (it->managed(backend)) throw GraphError("该端点由当前虚拟后端管理，请改用虚拟设备");
        if (port->exclusiveMs >= 0 && (!it->canUseExclusive() || !validExclusivePeriod(port->exclusiveMs)))
            throw GraphError("此端点不支持 WASAPI 独占，请选择共享模式");
        if (access.open)
            access.open(*port, *it);
        else
            port->resume(*it);
    } else if (backend == Backend::none) {
        throw GraphError("当前场景已关闭虚拟音频");
    } else if (backend == Backend::cable) {
        if (port->index != 4 || !cable()) throw GraphError("未检测到唯一的标准 VB-CABLE 播放端");
        port->resume(*cable());
    } else {
        if (backend == Backend::native && !installed) throw GraphError("未检测到 Kotoa 驱动");
        if (backend == Backend::banana && (!hasBanana || port->index % 4 >= 2))
            throw GraphError("需要安装 Voicemeeter Banana，仅支持两路输入和两路输出");
        if (bridgeFailed) closeBridge();
        if (!bridge.joinable()) {
            for (int i = 0; i < 8; ++i) virtuals[i] = bind(virtualId(i), direction(i));
            bananaError = 0;
            launching = backend == Backend::banana;
            port->resume();
            bridge = std::jthread([this](std::stop_token stop) {
                if (backend == Backend::banana)
                    runBanana(stop);
                else
                    runBridge(stop);
            });
            return;
        }
        port->resume();
    }
}

Value Devices::status() const {
    auto list = array();
    auto row = [&](const HardwareInfo& info, bool online, bool active = false) {
        const auto it = ports.find(info.id);
        const bool used = it != ports.end() && selected.contains(info.id);
        const Port* p = used ? it->second.get() : nullptr;
        const bool ready = p && p->ready;
        auto item = object({{"id", Text(info.id)},
                            {"kind", kindName(info.kind)},
                            {"name", info.name},
                            {"state", !online                    ? "offline"
                                      : (live && used && !ready) ? "guarded"
                                                                 : "online"},
                            {"active", p && p->running && ready}});
        if (online && info.usableDefault(backend)) put(item, "systemDefault", true);
        if (online && info.id.starts_with("asio:")) {
            if (info.format.channels) put(item, "channels", int(info.format.channels));
            if (info.format.rate) put(item, "sampleRate", int(info.format.rate));
            if (ready) {
                put(item, "streamRate", int(info.format.rate));
                put(item, "streamChannels", int(info.format.channels));
            }
        } else if (online && (info.id.starts_with("capture:") || info.id.starts_with("render:"))) {
            const auto mix = ready && p->running ? p->mixFormat.load() : DeviceFormat{};
            const bool exclusive = p && p->exclusiveMs >= 0;
            put(item, "exclusiveAvailable", info.canUseExclusive());
            if (exclusive) put(item, "exclusiveMs", p->exclusiveMs);
            // The endpoint property describes Windows shared mode, even
            // while the driver runs an exclusive stream at another rate.
            const auto format = info.format.known() || exclusive ? info.format : mix;
            if (format.known()) {
                put(item, "sampleRate", int(format.rate));
                put(item, "channels", int(format.channels));
            }
            if (mix.known()) {
                put(item, "streamRate", exclusive ? int(mix.rate) : clockRate);
                put(item, "streamChannels", int(mix.clientChannels()));
                if (exclusive) {
                    put(item, "periodFrames", int(p->periodFrames.load()));
                    put(item, "streamBits", int(p->streamBits.load()));
                    put(item, "floatingPoint", p->floatingPoint.load());
                    if (const auto us = p->streamLatencyUs.load(); us >= 0)
                        put(item, "streamLatencyMs", us / 1000.);
                }
            }
        }
        if (info.pid) {
            put(item, "pid", int(info.pid));
            put(item, "playing", info.playing);
        }
        if (info.id.starts_with("obs:")) {
            put(item, "listening", active);
            if (ready)
                put(item, "detail",
                    Text::fromUTF8(active ? "OBS 音频源已连接" : "等待 OBS 添加同编号的 Kotoa 音频源"));
        }
        if (p) {
            if (!ready && p->startupError.isNotEmpty())
                put(item, "detail", p->startupError);
            else if (p->isVirtual() && backend == Backend::banana && p->failed && bananaError)
                put(item, "detail", Text::fromUTF8(bananaMessage(bananaError)));
            else if (p->failed && p->exclusiveMs >= 0) {
                const auto code = p->code.load();
                put(item, "detail",
                    Text::fromUTF8(exclusiveError(code)) + Text::fromUTF8(" · 0x") +
                        Text::toHexString(int(code)));
            } else if (p->failed)
                put(item, "detail", Text::fromUTF8("打开失败 · 0x") + Text::toHexString(int(p->code.load())));
            else if (p->opening || (p->isVirtual() && launching && ready))
                put(item, "detail", Text::fromUTF8("连接中"));
            else if (p->disconnected && online && !ready)
                put(item, "detail", Text::fromUTF8("已重连 · 安全静音中"));
            if (p->isAsio()) {
                list.append(item);
                return;
            }
            put(item, "fill", int(p->fifo.fill()));
            put(item, "drift", p->fifo.correction.load());
            put(item, "drops", int(p->fifo.errors.load()));
            put(item, "underruns", int(p->fifo.underruns.load()));
            put(item, "overruns", int(p->fifo.overruns.load()));
            put(item, "gaps", int(p->fifo.discontinuities.load()));
            put(item, "initialGaps", int(p->initialGap.load()));
        }
        list.append(item);
    };
    for (int i = 0; i < 8; ++i) {
        if (backend == Backend::cable && i == 4)
            row({virtualId(i), direction(i), Text::fromUTF8("VB-CABLE · CABLE Output")}, cable() != nullptr);
        else if (backend == Backend::banana && i % 4 < 2)
            row({virtualId(i), direction(i),
                 i == 0   ? "Voicemeeter Input"
                 : i == 1 ? "Voicemeeter AUX Input"
                 : i == 4 ? "Voicemeeter Out B1"
                          : "Voicemeeter Out B2"},
                hasBanana);
        else if (backend == Backend::native)
            row({virtualId(i), direction(i), Text(i < 4 ? "Kotoa Play " : "Kotoa Mic ") + Text(i % 4 + 1)},
                installed);
    }
    for (int i = 1; i <= int(obslink::buses); ++i)
        row({"obs:" + std::to_string(i), Kind::destination, "OBS " + Text(i)}, true,
            obslink::Publisher::listening(i));
    for (const auto& d : hardware)
        if (!d.managed(backend))
            row(d, true);
        else if (selected.contains(d.id))
            row(d, false);
    if (asioConfig.enabled) {
        for (const auto& pair : asio.channels()) {
            HardwareInfo d{pair.id, pair.kind, pair.name};
            d.format.channels = pair.count;
            d.format.rate = pair.rate;
            row(d, true);
        }
        for (const auto& id : selected) {
            const auto& p = *ports.at(id);
            if (p.isAsio() && std::none_of(asio.channels().begin(), asio.channels().end(),
                                           [&](const auto& pair) { return pair.id == id; }))
                row({id, p.kind, {}}, asio.available(id));
        }
    }
    return object({{"type", "devices"},
                   {"asio", asio.status()},
                   {"devices", list},
                   {"driver", installed},
                   {"cable", cable() != nullptr},
                   {"banana", hasBanana},
                   {"processCapture", supportsAppAudio()},
                   {"bananaConnected", backend == Backend::banana && connected.load()}});
}
Devices::Connections Devices::connections() const {
    Connections result{backend};
    for (const auto& id : selected) {
        const auto& p = ports.at(id);
        if ((!p->opening && !p->ready) || p->failed || p->disconnected) continue;
        // Only a successfully started exclusive stream can be restored.
        if (p->exclusiveMs >= 0 && !p->ready) continue;
        result.open.emplace(id, Binding{p->boundEndpoint, p->appPid, p->appBirth, p->exclusiveMs});
    }
    return result;
}

bool Devices::matches(const Id& id, const Binding& binding, Backend mode) const {
    if (id.starts_with("obs:")) return true;
    if (id.starts_with("mic:") || id.starts_with("play:")) {
        if (mode == Backend::banana) return hasBanana;
        if (mode == Backend::native) return installed;
        return mode == Backend::cable && id == "mic:1" && cable() && cable()->id == binding.endpoint;
    }
    if (id != binding.endpoint || id.starts_with("unbound:")) return false;
    if (id.starts_with("asio:")) return !binding.pid && !binding.created && asio.available(id);
    return std::any_of(hardware.begin(), hardware.end(), [&](const HardwareInfo& d) {
        return d.id == id && !d.managed(mode) && d.pid == binding.pid && d.created == binding.created &&
               (binding.exclusiveMs < 0 || d.canUseExclusive());
    });
}

// A device can disappear while its scene is dormant, or before startup.
// Replugging it later must not silently re-arm that scene.
void Devices::forgetDisconnected() {
    for (auto& [scene, saved] : remembered)
        std::erase_if(saved.open,
                      [&](const auto& item) { return !matches(item.first, item.second, saved.mode); });
}

void Devices::reopen(const Connections& saved) {
    if (saved.mode != backend) return;
    std::vector<Id> group;
    for (const auto& [id, binding] : saved.open) {
        if (!selected.contains(id) || !matches(id, binding, backend)) continue;
        auto& port = *ports.at(id);
        if (port.opening || port.ready || port.exclusiveMs != binding.exclusiveMs) continue;
        if (port.isAsio()) {
            if (asioConfig.enabled) group.push_back(id);
            continue;
        }
        try {
            resume(id);
        } catch (const GraphError& error) {
            // A missing or occupied port must not take down other paths.
            port.startupError = Text::fromUTF8(error.what());
        }
    }
    try {
        resumeAsio(group);
    } catch (const GraphError& error) {
        if (group.empty()) throw;
        for (const auto& id : group) {
            auto& port = *ports.at(id);
            port.failed = true;
            port.startupError = Text::fromUTF8(error.what());
        }
        syncAsio();
    }
}

// Retain the original top-level fields for profiles created before scene
// recall. A stopped port is absent, even if another scene uses that device.
Value Devices::startupState() const {
    const auto serialize = [](const Connections& saved) {
        auto open = array();
        for (const auto& [id, b] : saved.open) {
            auto item = object({{"id", Text(id)},
                                {"endpoint", Text(b.endpoint)},
                                {"pid", int(b.pid)},
                                {"created", Text(juce::int64(b.created))}});
            if (b.exclusiveMs >= 0) put(item, "exclusiveMs", b.exclusiveMs);
            open.append(item);
        }
        return object({{"backend", int(saved.mode)}, {"open", open}});
    };
    auto state = serialize(connections());
    auto others = array();
    for (const auto& [id, saved] : remembered) {
        if (saved.open.empty()) continue;
        auto entry = serialize(saved);
        put(entry, "scene", Text(id));
        others.append(entry);
    }
    put(state, "scenes", others);
    return state;
}

bool Devices::restore(const Value& previous) {
    const auto parse = [](const Value& value, Connections& result) {
        const auto* open = value["open"].getArray();
        if (!open || open->size() > 256 || !value["backend"].isInt() || int(value["backend"]) < 0 ||
            int(value["backend"]) > int(Backend::none))
            return false;
        result.mode = Backend(int(value["backend"]));
        for (const auto& v : *open) {
            if (!v["id"].isString() || str(v["id"]).empty() || !v["endpoint"].isString() ||
                !v["pid"].isInt() || !v["created"].isString())
                return false;
            const auto created = v["created"].toString().getLargeIntValue();
            if (created < 0 || Text(created) != v["created"].toString()) return false;
            Binding binding{str(v["endpoint"]), DWORD(int(v["pid"])), uint64_t(created)};
            if (v.hasProperty("exclusiveMs")) {
                const auto& ms = v["exclusiveMs"];
                if (!ms.isInt() || !validExclusivePeriod(int(ms)) || binding.pid || binding.created ||
                    str(v["id"]) != binding.endpoint ||
                    (!binding.endpoint.starts_with("capture:") && !binding.endpoint.starts_with("render:")))
                    return false;
                binding.exclusiveMs = int(ms);
            }
            if (!result.open.emplace(str(v["id"]), std::move(binding)).second) return false;
        }
        return true;
    };
    // Validate the entire file before opening a single device.
    Connections current{};
    if (!parse(previous, current)) return false;
    std::map<Id, Connections> others;
    if (previous.hasProperty("scenes")) {
        const auto* scenes = previous["scenes"].getArray();
        if (!scenes) return false;
        for (const auto& v : *scenes) {
            const auto id = str(v["scene"]);
            if (!v["scene"].isString() || id.empty() || id == activeScene || others.contains(id) ||
                !parse(v, others[id]))
                return false;
        }
    }
    remembered = std::move(others);
    forgetDisconnected();
    reopen(current);
    return true;
}

unsigned Devices::errors() const {
    unsigned total = backend == Backend::native && connected ? driverDrops.load() : 0;
    total += asio.errors();
    if (live)
        for (const auto& [id, p] : ports)
            if (selected.contains(id)) total += p->fifo.errors;
    return total;
}

void Devices::runBridge(std::stop_token stop) {
    const auto fail = [&](DWORD code) {
        for (auto& port : virtuals) {
            if (port->ready.exchange(false)) {
                port->code = code;
                port->failed = true;
            }
            port->running = false;
        }
        connected = false;
        bridgeFailed = true;
    };
    Handle device(CreateFileW(L"\\\\.\\KotoaAudioBridge", GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    PeriodicClock timer;
    if (device.value == INVALID_HANDLE_VALUE || !timer.start()) {
        fail(GetLastError());
        return;
    }
    AudioPriority priority;
    connected = true;
    transport::Packet packet{};
    Pair data[block];
    while (!stop.stop_requested() && timer.wait()) {
        packet.protocol = transport::version;
        packet.enabled = 0;
        for (int i = 0; i < 8; ++i) {
            auto& p = *virtuals[i];
            if (p.ready && (i < 4 || !panic)) packet.enabled |= 1u << i;
            if (i < 4) continue;
            if (p.flushOutput.exchange(false)) p.fifo.discard();
            if (!(packet.enabled & (1u << i)) || !p.running) {
                p.fifo.discard();
                std::fill_n(packet.mic[i - 4], block, transport::Frame{});
                continue;
            }
            p.fifo.take(data, block);
            for (unsigned j = 0; j < block; ++j)
                packet.mic[i - 4][j] = {short(data[j].l * 32767), short(data[j].r * 32767)};
        }
        DWORD length = 0;
        if (!DeviceIoControl(device, transport::exchange, &packet, sizeof(packet), &packet, sizeof(packet),
                             &length, nullptr)) {
            fail(GetLastError());
            return;
        }
        if (length != sizeof(packet) || packet.protocol != transport::version) {
            fail(ERROR_INVALID_DATA);
            return;
        }
        driverDrops = packet.drops;
        for (int i = 0; i < 8; ++i) {
            auto& p = *virtuals[i];
            p.running = !!(packet.running & (1u << i));
            if (i >= 4 || !p.ready) continue;
            for (unsigned j = 0; j < block; ++j) {
                const auto [l, r] = packet.play[i][j];
                data[j] = {l / 32768.f, r / 32768.f};
            }
            p.fifo.push(data, block);
        }
    }
    connected = false;
    if (!stop.stop_requested()) fail(ERROR_TIMEOUT);
}
} // namespace kotoa
