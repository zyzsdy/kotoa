// SPDX-License-Identifier: AGPL-3.0-only
#include "Session.h"
#include "Wasapi.h"
#include <wrl/implements.h>
#include <iostream>

using namespace kotoa;
using namespace Microsoft::WRL;
namespace {
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "failed at line " << __LINE__ << ": " #x "\n";                                      \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)

void codecs() {
    for (unsigned bits : {16u, 24u, 32u})
        for (unsigned valid : {16u, 20u, 24u, 32u}) {
            if (valid > bits) continue;
            WasapiPcm pcm(48000, 2, bits, valid, false, true);
            BYTE data[9]{};
            const unsigned n = bits / 8;
            data[2 * n] = 0x5c;
            pcm.write(data, {-.5f, .25f});
            CHECK(data[n - 1] == 0xc0 && data[2 * n - 1] == 0x20 && data[2 * n] == 0x5c);
            CHECK(pcm.read(data).l == -.5f && pcm.read(data).r == .25f);
            pcm.write(data, {1.5f, -1.5f});
            CHECK(pcm.read(data).l >= .99996f && pcm.read(data).r == -1.f);
            CHECK(data[n - 1] == 0x7f && data[2 * n - 1] == 0x80);
            uint32_t raw{};
            std::memcpy(&raw, data, n);
            CHECK(!(raw & ((1u << (bits - valid)) - 1)));
        }
    WasapiPcm mono(44100, 1, 32, 32, true, false);
    float sample = NAN;
    auto* bytes = reinterpret_cast<BYTE*>(&sample);
    CHECK(mono.read(bytes).r == 0);
    mono.write(bytes, {.75f, -.25f});
    CHECK(sample == .25f && mono.read(bytes).l == .25f && mono.read(bytes).r == .25f);
    mono.write(bytes, {INFINITY, 0});
    CHECK(sample == 0);
}

// The real event loop talks only to this in-memory endpoint. Every release
// signals one more period, so tests need neither hardware nor timing sleeps.
struct Simulation {
    bool capture;
    WasapiPcm pcm;
    UINT32 frames;
    std::atomic<bool> panic{};
    Engine engine;
    RenderClock clock{engine};
    Port port{capture ? "capture:test" : "render:test", capture ? Kind::source : Kind::destination, panic,
              &clock};
    std::stop_source stop;
    int opened{}, released{}, initialized{}, started{}, stopped{}, packets{}, missed{};
    bool align{}, unsupported{}, starve{}, unplug{};
    HRESULT error = S_OK;
    REFERENCE_TIME requested{};
    std::vector<BYTE> data = std::vector<BYTE>(frames * pcm.wave.Format.nBlockAlign);
    int graphCount() const {
        const auto rate = pcm.wave.Format.nSamplesPerSec;
        const auto at = uint64_t(packets) * frames;
        return int((at + frames) * clockRate / rate - at * clockRate / rate);
    }
    HRESULT run(int ms = 0);
};

class FakeClient final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IAudioClient, IAudioCaptureClient,
                                             IAudioRenderClient> {
    Simulation& s;
    HANDLE event{};
    bool initialized = false;
    bool primed = false;
    HRESULT next() {
        const bool fast = !s.capture && s.port.exclusiveMs == 0 &&
                          s.frames * 1000ull <= 5ull * s.pcm.wave.Format.nSamplesPerSec;
        CHECK(s.clock.timerFrames() == (fast ? 120u : 240u));
        s.clock.tick(int(s.clock.timerFrames()));
        if (s.unplug && s.packets == 8) return AUDCLNT_E_DEVICE_INVALIDATED;
        if (s.starve || (s.packets == 3 && !s.missed)) {
            ++s.missed;
            SetEvent(event);
            return AUDCLNT_E_BUFFER_ERROR;
        }
        return S_OK;
    }
    void advance() {
        if (++s.packets == 40)
            s.stop.request_stop();
        else
            SetEvent(event);
    }
    void exchange() {
        Block b;
        for (int left = s.graphCount(); left > 0; left -= maxBlock) {
            const auto n = std::min(maxBlock, left);
            if (s.capture) {
                s.port.read(b, n, 0);
                if (s.packets >= 25) {
                    CHECK(std::abs(b[0][n - 1] - .25f) < .0001f);
                    CHECK(std::abs(b[1][n - 1] - .25f) < .0001f);
                }
            } else {
                b[0].fill(.25f);
                b[1].fill(.25f);
                s.port.write(b, n);
            }
        }
    }

  public:
    explicit FakeClient(Simulation& state) : s(state) { ++s.opened; }
    ~FakeClient() override { ++s.released; }
    HRESULT STDMETHODCALLTYPE IsFormatSupported(AUDCLNT_SHAREMODE mode, const WAVEFORMATEX* fmt,
                                                WAVEFORMATEX** closest) override {
        CHECK(mode == AUDCLNT_SHAREMODE_EXCLUSIVE && !closest);
        const auto& target = s.pcm.wave.Format;
        if (s.unsupported || target.cbSize != fmt->cbSize ||
            std::memcmp(&s.pcm.wave, fmt, sizeof(target) + target.cbSize) != 0)
            return AUDCLNT_E_UNSUPPORTED_FORMAT;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME*, REFERENCE_TIME* minimum) override {
        *minimum = 30000;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME duration,
                                         REFERENCE_TIME period, const WAVEFORMATEX* fmt, LPCGUID) override {
        CHECK(!initialized && flags == AUDCLNT_STREAMFLAGS_EVENTCALLBACK && duration == period);
        CHECK(IsFormatSupported(mode, fmt, nullptr) == S_OK);
        initialized = true;
        if (++s.initialized == 1) {
            CHECK(period == std::max<REFERENCE_TIME>(30000, s.port.exclusiveMs * 10000));
            if (s.align) return AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED;
        }
        s.requested = period;
        return s.error;
    }
    HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32* frames) override {
        *frames = s.frames;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE e) override {
        event = e;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamLatency(REFERENCE_TIME* latency) override {
        *latency = 37000;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetService(REFIID iid, void** out) override {
        CHECK(iid == (s.capture ? __uuidof(IAudioCaptureClient) : __uuidof(IAudioRenderClient)));
        return QueryInterface(iid, out);
    }
    HRESULT STDMETHODCALLTYPE Start() override {
        CHECK(event && (s.capture || primed));
        ++s.started;
        SetEvent(event);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override {
        ++s.stopped;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Reset() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetNextPacketSize(UINT32*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetBuffer(BYTE** data, UINT32* count, DWORD* flags, UINT64*, UINT64*) override {
        CHECK(s.capture && s.started && s.port.ready);
        if (auto hr = next(); FAILED(hr)) return hr;
        *count = s.frames;
        *flags = s.packets == 0 || s.packets == 12 ? AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY : 0;
        if (s.packets == 7) {
            *flags = AUDCLNT_BUFFERFLAGS_SILENT;
            *data = nullptr;
        } else {
            *data = s.data.data();
            for (unsigned i = 0; i < s.frames; ++i)
                s.pcm.write(*data + i * s.pcm.wave.Format.nBlockAlign, {.25f, .25f});
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 count) override {
        CHECK(s.capture && count == s.frames);
        exchange();
        advance();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBuffer(UINT32 count, BYTE** data) override {
        CHECK(!s.capture && count == s.frames);
        if (s.started) {
            if (auto hr = next(); FAILED(hr)) return hr;
            s.panic = s.packets >= 38;
            exchange();
        }
        *data = s.data.data();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 count, DWORD flags) override {
        CHECK(!s.capture && count == s.frames);
        if (!s.started) {
            CHECK(!primed && flags == AUDCLNT_BUFFERFLAGS_SILENT);
            primed = true;
            return S_OK;
        }
        if (s.panic)
            CHECK(flags == AUDCLNT_BUFFERFLAGS_SILENT && !s.port.fifo.fill());
        else if (s.packets >= 25) {
            CHECK(!flags);
            const auto sample = s.pcm.read(s.data.data() + (count - 1) * s.pcm.wave.Format.nBlockAlign);
            CHECK(std::abs(sample.l - .25f) < .0001f && std::abs(sample.r - .25f) < .0001f);
        }
        advance();
        return S_OK;
    }
};

HRESULT Simulation::run(int ms) {
    port.exclusiveMs = ms;
    try {
        runExclusiveWasapi(port, stop.get_token(), 2, [&](IAudioClient** out) {
            CHECK(opened == released);
            return Make<FakeClient>(*this).CopyTo(out);
        });
    } catch (HRESULT hr) {
        CHECK(!clock.fastOutputs && clock.timerFrames() == 240);
        return hr;
    }
    CHECK(!clock.fastOutputs && clock.timerFrames() == 240);
    return S_OK;
}
void streams() {
    for (bool capture : {true, false}) {
        for (auto pcm :
             {WasapiPcm(48000, 2, 32, 32, true, true), WasapiPcm(44100, 1, 16, 16, false, false),
              WasapiPcm(96000, 2, 32, 24, false, true), WasapiPcm(192000, 2, 24, 24, false, false)}) {
            const auto& f = pcm.wave.Format;
            Simulation sim{capture, pcm, f.nSamplesPerSec / 200 + 7};
            sim.align = true;
            CHECK(sim.run(5) == S_OK);
            CHECK(sim.requested == (10000000LL * sim.frames + f.nSamplesPerSec / 2) / f.nSamplesPerSec);
            CHECK(sim.opened == 2 && sim.released == 2 && sim.started == 1 && sim.stopped == 1);
            CHECK(sim.packets == 40 && sim.missed == 1 && !sim.port.ready && !sim.port.running);
            CHECK(sim.port.streamLatencyUs == 3700 && sim.port.periodFrames == sim.frames);
            CHECK(sim.port.mixFormat.load().rate == f.nSamplesPerSec && sim.port.streamBits == pcm.valid);
            CHECK(sim.port.floatingPoint == pcm.floating);
            if (capture) CHECK(sim.port.initialGap == 1 && sim.port.fifo.discontinuities == 2);
        }
        const WasapiPcm stereo(48000, 2, 16, 16, false, false);
        {
            Simulation shortest{capture, stereo, 144};
            CHECK(shortest.run() == S_OK && shortest.packets == 40 && shortest.requested == 30000);
        }
        Simulation busy{capture, stereo, 144};
        busy.error = AUDCLNT_E_DEVICE_IN_USE;
        CHECK(busy.run() == AUDCLNT_E_DEVICE_IN_USE && busy.requested == 30000 && !busy.started);
        Simulation disabled{capture, stereo, 480};
        disabled.error = AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
        CHECK(disabled.run(10) == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED && disabled.opened == 1);
        Simulation lost{capture, stereo, 144};
        lost.unplug = true;
        CHECK(lost.run() == AUDCLNT_E_DEVICE_INVALIDATED && !lost.port.ready && lost.stopped == 1);
        Simulation invalid{capture, stereo, 144};
        invalid.unsupported = true;
        CHECK(invalid.run() == AUDCLNT_E_UNSUPPORTED_FORMAT && !invalid.initialized);
        Simulation missing{capture, stereo, 144};
        missing.starve = true;
        CHECK(missing.run() == AUDCLNT_E_BUFFER_ERROR && missing.missed == 8 && !missing.port.ready);
    }
    std::cout << "Exclusive input/output, aligned reopen, PCM, resampling, panic and failures passed\n";
}

// Same microphone, separate mixes. Only the OBS branch goes through a
// lookahead processor. Exercise the actual engine, endpoint queues and OBS
// writer while advancing both hardware clocks without opening a device.
void monitorRouting() {
    struct Lookahead final : Effect {
        DelayLine line;
        Lookahead() { line.prepare(latency()); }
        int latency() const noexcept override { return 1920; }
        void process(Block& io, int n, std::span<Auxiliary>) noexcept override { line.apply(io, n); }
    };
    Engine engine;
    RenderClock clock(engine);
    clock.fastOutputs = 1;
    CHECK(clock.timerFrames() == 120);
    CHECK(clock.callback(256, 48000, [](Engine&) {}));
    CHECK(clock.timerFrames() == 240 && clock.renderFrames == 256);
    clock.tick(240);
    CHECK(!engine.rendered);
    clock.externalFrames = 0;
    CHECK(clock.timerFrames() == 120);
    auto mic = std::make_shared<Port>("capture:mic", Kind::source, engine.panic, &clock);
    auto phones = std::make_shared<Port>("render:phones", Kind::destination, engine.panic, &clock);
    auto obs = std::make_shared<Port>("obs:1", Kind::destination, engine.panic, &clock);
    constexpr unsigned period = 144, pulse = 4800;
    mic->fifo.setPeriod(period, ClockFifo::Mode::exclusiveCapture);
    phones->fifo.setPeriod(period, ClockFifo::Mode::fastMonitor);
    mic->ready = phones->ready = true;
    obs->resume();
    obslink::Subscriber receiver;
    CHECK(receiver.connect(1));
    Graph graph{{{"mic", Kind::source, 48000, 2, mic->id},
                 {"monitor"},
                 {"master", Kind::mixer, 48000, 2, "", 0, false, {{"lag", "lookahead"}}},
                 {"phones", Kind::destination, 48000, 2, phones->id},
                 {"stream", Kind::destination, 48000, 2, obs->id}},
                {{"dry", "mic", "monitor"},
                 {"wet", "mic", "master"},
                 {"cue", "monitor", "phones"},
                 {"live", "master", "stream"}}};
    auto* plan = engine.publish(std::make_shared<Plan>(
        graph, [&](const Id& id, Kind) { return id == mic->id   ? mic
                                                : id == obs->id ? obs
                                                                : phones; },
        [](Slot&, int, int) { return std::make_shared<Lookahead>(); }));
    CHECK(plan->latency("phones") == 0 && plan->latency("stream") == 40);
    unsigned headphonePeak{}, streamPeak{}, sent{};
    obslink::Audio packet{};
    uint64_t stamp{};
    unsigned next = clock.timerFrames();
    for (unsigned t = 24; t <= 14520; t += 24) {
        if (t % period == 0) {
            ClockFifo::Pair samples[period]{};
            if (t > pulse && t <= pulse + period) samples[pulse + period - t] = {.75f, .75f};
            mic->fifo.push(samples, period);
            if (phones->ready) {
                phones->fifo.take(samples, period);
                for (unsigned i = 0; i < period; ++i)
                    if (samples[i].l > .3f) headphonePeak = t + i;
            }
        }
        if (t != next) continue;
        clock.tick(int(clock.timerFrames()));
        CHECK(engine.rendered == t);
        if (t >= sent + obslink::frames) {
            CHECK(receiver.receive(packet, stamp));
            for (unsigned i = 0; i < packet.size(); ++i)
                if (packet[i].left > .3f) streamPeak = sent + i;
            sent += unsigned(packet.size());
        }
        CHECK(!receiver.receive(packet, stamp));
        if (t == 12120) {
            // Stop halfway through an OBS packet. The next 240-frame render
            // must finish the pending packet and retain its own second half.
            phones->ready = false;
            clock.fastOutputs = 0;
        }
        next += clock.timerFrames();
    }
    CHECK(sent == 14400 && !mic->fifo.errors && !phones->fifo.errors);
    CHECK(headphonePeak > pulse && headphonePeak < pulse + 1200);
    CHECK(streamPeak >= pulse + 1920 && streamPeak < pulse + 2880);
    std::cout << "Simulated 3 ms endpoints, impulse at " << pulse << ", headphones at " << headphonePeak
              << ", OBS with 40 ms lookahead at " << streamPeak << ", " << sent / obslink::frames
              << " continuous OBS packets\n";
}

void connections() {
    std::atomic<bool> panic{};
    std::vector<HardwareInfo> list{{"capture:mic", Kind::source, "Mic"},
                                   {"render:phones", Kind::destination, "Phones"},
                                   {"render:cable", Kind::destination, "Cable", EndpointRole::cableSend}};
    std::map<Id, int> opens;
    DeviceAccess io{[&] { return list; },
                    [&](Port& p, const HardwareInfo& d) {
                        ++opens[p.id];
                        p.shutdown();
                        p.boundEndpoint = d.id;
                        p.disconnected = false;
                        p.mixFormat = DeviceFormat{48000, 2};
                        p.periodFrames = 256;
                        p.streamBits = 24;
                        p.streamLatencyUs = 6300;
                        p.ready = p.running = true;
                    }};
    Devices devices(panic, io);
    devices.refresh();
    Graph graph{{{"input", Kind::source, 48000, 2, "capture:mic"},
                 {"output", Kind::destination, 48000, 2, "render:phones"},
                 {"again", Kind::destination, 48000, 2, "render:phones"},
                 {"broadcast", Kind::destination, 48000, 2, "obs:1"},
                 {"cable", Kind::destination, 48000, 2, "render:cable"}}};
    for (const auto& node : graph.nodes) devices.bind(node.device, node.kind);
    const auto mic = devices.bind("capture:mic", Kind::source);
    const auto phones = devices.bind("render:phones", Kind::destination);
    const auto obs = devices.bind("obs:1", Kind::destination);
    devices.activate(graph, Backend::none, "show");
    devices.resume(mic->id);
    devices.resume(phones->id);
    devices.resume(obs->id);
    const auto shared = devices.startupState();
    const auto obsGeneration = obs->connection.load();
    const auto micGeneration = mic->connection.load();
    WasapiPeriods periods{{phones->id, 0}};
    CHECK(devices.configureWasapi(periods));
    CHECK(!phones->ready && mic->ready && mic->connection == micGeneration);
    CHECK(devices.restore(shared) && !phones->ready); // old permissions are shared only
    devices.resume(phones->id);
    CHECK(!devices.configureWasapi(periods));
    CHECK(obs->ready && obs->connection == obsGeneration);
    CHECK(phones->ready && phones->exclusiveMs == 0 && opens[phones->id] == 2);
    auto status = devices.status();
    auto find = [&](const Id& id) {
        for (const auto& row : *status["devices"].getArray())
            if (str(row["id"]) == id) return row;
        throw std::runtime_error("missing status");
    };
    auto d = find(phones->id);
    CHECK(int(d["periodFrames"]) == 256 && double(d["streamLatencyMs"]) == 6.3);
    CHECK(int(d["streamBits"]) == 24 && d["exclusiveMs"].isInt() && int(d["exclusiveMs"]) == 0);
    CHECK(find(mic->id)["exclusiveMs"].isVoid() && !bool(find("render:cable")["exclusiveAvailable"]));
    const auto saved = devices.startupState();
    devices.hold(phones->id);
    CHECK(devices.restore(saved) && phones->ready);
    periods[phones->id] = 10;
    devices.configureWasapi(periods);
    CHECK(devices.restore(saved) && !phones->ready);
    CHECK(obs->ready && obs->connection == obsGeneration && mic->connection == micGeneration);
    periods[mic->id] = 5;
    periods["render:cable"] = 5;
    devices.configureWasapi(periods);
    CHECK(!mic->ready);
    bool refused = false;
    try {
        devices.resume("render:cable");
    } catch (const GraphError&) {
        refused = true;
    }
    CHECK(refused && !opens["render:cable"]);
    devices.resume(mic->id);
    devices.resume(phones->id);
    CHECK(phones->exclusiveMs == 10 && mic->exclusiveMs == 5);
    devices.activate(graph, Backend::none, "copy", {}, periods);
    CHECK(!mic->ready && !phones->ready && !obs->ready);
    devices.activate(graph, Backend::none, "show", {}, periods);
    CHECK(mic->ready && phones->ready && obs->ready);
    list.erase(list.begin() + 1);
    devices.refresh();
    CHECK(!phones->ready && phones->disconnected && mic->ready && obs->ready);
    list.push_back({phones->id, Kind::destination, "Phones"});
    devices.refresh();
    CHECK(!phones->ready && devices.exclusivePeriod(phones->id) == 10);
    phones->failed = true;
    phones->code = AUDCLNT_E_DEVICE_IN_USE;
    status = devices.status();
    CHECK(find(phones->id)["detail"].toString().contains("0x8889000a"));
    CHECK(devices.configureWasapi({}) && !phones->failed && !mic->ready && obs->ready);
    CHECK(devices.restore(saved) && !phones->ready);
    auto corrupt = saved.clone();
    put(corrupt["open"].getArray()->getReference(0), "exclusiveMs", false);
    CHECK(!devices.restore(corrupt));
    std::cout << "Endpoint sharing, OBS continuity, mode-specific consent, recall and unplug passed\n";
}

void sessionSettings() {
    auto scene = juce::JSON::parse(R"json({
        "id":"live","backend":"none","nodes":[
            {"id":"phones","kind":"destination","device":"render:test","rate":48000,
             "channels":2,"db":0,"mute":false,"slots":[]}],
        "wires":[],"wasapiExclusive":[{"device":"render:test","periodMs":0}]
    })json");
    int opens = 0, timerFrames = 0;
    RenderClock* clock = nullptr;
    DeviceAccess io{[] { return std::vector<HardwareInfo>{{"render:test", Kind::destination, "Phones"}}; },
                    [&](Port& port, const HardwareInfo& info) {
                        ++opens;
                        CHECK(port.exclusiveMs == (opens == 1 ? 0 : -1));
                        clock = port.renderClock;
                        port.boundEndpoint = info.id;
                        port.ready = port.running = true;
                    }};
    int accepted = 0, rejected = 0, errors = 0;
    const auto root = File::getSpecialLocation(File::currentExecutableFile)
                          .getParentDirectory()
                          .getChildFile("wasapi-testdata");
    Session session(
        root,
        [&](const Value& msg) {
            if (msg["type"] == "ack") ++accepted;
            if (msg["type"] == "reject") ++rejected;
            if (msg["type"] == "error") ++errors;
            if (msg["type"] == "meters") timerFrames = int(msg["timerFrames"]);
        },
        true, false, io);
    session.command(object({{"type", "ready"}}));
    auto sync = [&](Value value) {
        session.command(object({{"type", "sync"}, {"tx", 1}, {"scene", value}}));
    };
    sync(scene);
    CHECK(accepted == 1 && !opens);
    for (const auto& json :
         {"false", "[{}]", R"([{"device":"render:test","periodMs":true}])",
          R"([{"device":"render:test","periodMs":1}])", R"([{"device":"render:other","periodMs":5}])",
          R"([{"device":"obs:1","periodMs":5}])",
          R"([{"device":"render:test","periodMs":0},{"device":"render:test","periodMs":0}])"}) {
        auto bad = scene.clone();
        put(bad, "wasapiExclusive", juce::JSON::parse(json));
        const int before = rejected;
        sync(bad);
        CHECK(rejected == before + 1);
    }
    const auto shared = object({{"type", "resume"}, {"id", "render:test"}});
    auto exclusive = shared.clone();
    put(exclusive, "exclusiveMs", 0);
    put(exclusive, "sceneId", "old");
    session.command(shared);
    session.command(exclusive);
    CHECK(errors == 2 && !opens);
    put(exclusive, "sceneId", "live");
    session.command(exclusive);
    CHECK(opens == 1 && clock);
    auto expectPeriod = [&](int n) {
        for (int i = 0; i < 200 && timerFrames != n; ++i) {
            session.tick();
            Sleep(2);
        }
        CHECK(timerFrames == n);
    };
    expectPeriod(240);
    ++clock->fastOutputs;
    expectPeriod(120);
    --clock->fastOutputs;
    expectPeriod(240);
    auto changed = scene.clone();
    put(changed, "wasapiExclusive", array());
    sync(changed);
    session.command(exclusive);
    CHECK(accepted == 2 && errors == 3 && opens == 1);
    session.command(shared);
    CHECK(opens == 2);
    std::cout << "Invalid scene settings and stale start commands rejected without opening hardware\n";
}
} // namespace
int main() {
    CHECK(SetEnvironmentVariableW(L"KOTOA_OBS_TEST_ID", std::to_wstring(obslink::nowNs()).c_str()));
    juce::ScopedJuceInitialiser_GUI init;
    codecs();
    streams();
    monitorRouting();
    connections();
    sessionSettings();
}
