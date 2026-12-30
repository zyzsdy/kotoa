// SPDX-License-Identifier: AGPL-3.0-only
#include "Session.h"
#include "AsioPcm.h"
#include "TestHeap.h"
#include <iostream>

using namespace kotoa;
namespace {
#define CHECK(x)                                                                                             \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            std::cerr << "line " << __LINE__ << ": " #x "\n";                                                \
            std::exit(1);                                                                                    \
        }                                                                                                    \
    } while (false)

const Id first = "{00000000-1234-1234-1234-123456789ABC}";
const Id second = "{00000000-1234-1234-1234-123456789DEF}";

// Manual switches after the initial synchronous callback make it possible
// to check the very first sample of each block, including after resets.
struct Driver final : IASIO {
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override { return --references; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    std::atomic<unsigned> references{}, opens{}, starts{}, stops{}, disposals{}, panels{}, created{}, rates{};
    std::atomic<bool> renamed{}, rejectRate{}, failStart{}, stalled{}, invalidFormat{}, present{true};
    std::atomic<int> rate{44100};
    std::atomic<int> fixed{}, channels{3}, granularity{-1}, latencyAdjustment{};
    std::atomic<bool> fault{}, groups{}, driftOnOpen{}, renameOnOpen{}, failStop{}, modeless{};
    std::atomic<bool> requireDuplex{};
    std::atomic<HWND> panel{};
    ASIOCallbacks callbacks{};
    std::vector<ASIOBufferInfo> buffers;
    std::vector<std::array<std::array<float, 2048>, 2>> data{32};
    int size{};
    ASIOBool init(void* handle) override {
        ++opens;
        if (fault) RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, 0, 0, nullptr);
        return handle != nullptr;
    }
    void getDriverName(char*) override {}
    long getDriverVersion() override { return 1; }
    void getErrorMessage(char*) override {}
    ASIOError getChannels(long* in, long* out) override {
        *in = *out = channels;
        return ASE_OK;
    }
    ASIOError getLatencies(long* in, long* out) override {
        *in = size;
        *out = size * 2 + latencyAdjustment;
        return ASE_OK;
    }
    ASIOError getBufferSize(long* a, long* b, long* pref, long* step) override {
        *a = 32;
        *b = 2048;
        *pref = 128;
        *step = granularity;
        if (fixed) {
            *a = *b = *pref = fixed;
            *step = 0;
        }
        return ASE_OK;
    }
    ASIOError canSampleRate(double) override { return ASE_OK; }
    ASIOError getSampleRate(double* value) override {
        *value = rate;
        return ASE_OK;
    }
    ASIOError setSampleRate(double value) override {
        ++rates;
        if (rejectRate) return ASE_NoClock;
        rate = int(value);
        return ASE_OK;
    }
    ASIOError getClockSources(ASIOClockSource*, long*) override { return ASE_NotPresent; }
    ASIOError setClockSource(long) override { return ASE_NotPresent; }
    ASIOError getSamplePosition(ASIOSamples*, ASIOTimeStamp*) override { return ASE_NotPresent; }
    ASIOError getChannelInfo(ASIOChannelInfo* info) override {
        const char* label = info->isInput ? (renamed ? "Changed" : "Mic") : "Monitor";
        info->channelGroup = groups && info->channel >= 3;
        std::snprintf(info->name, sizeof(info->name), "%s %ld", label, info->channel + 1);
        info->type = invalidFormat ? ASIOSTDSDInt8LSB1 : ASIOSTFloat32LSB;
        return ASE_OK;
    }
    ASIOError createBuffers(ASIOBufferInfo* info, long count, long n, ASIOCallbacks* calls) override {
        ++created;
        CHECK(n <= 2048 && n > 0 && count <= 32 && count > 0);
        if (requireDuplex && std::all_of(info, info + count, [&](const auto& channel) {
                return channel.isInput == info->isInput;
            }))
            return ASE_InvalidMode;
        size = n;
        callbacks = *calls;
        for (int i = 0; i < count; ++i) {
            const auto index = info[i].channelNum + (info[i].isInput ? 0 : channels.load());
            for (int bank = 0; bank < 2; ++bank) {
                data[index][bank].fill(info[i].isInput ? .125f : 1.f);
                info[i].buffers[bank] = data[index][bank].data();
            }
        }
        buffers.assign(info, info + count);
        if (driftOnOpen) rate = 96000;
        if (renameOnOpen) renamed = true;
        return ASE_OK;
    }
    ASIOError start() override {
        ++starts;
        for (const auto& b : buffers)
            if (!b.isInput)
                for (auto* ptr : b.buffers)
                    for (int i = 0; i < size; ++i) CHECK(static_cast<float*>(ptr)[i] == 0.f);
        if (failStart) return ASE_HWMalfunction;
        if (!stalled) callbacks.bufferSwitch(0, ASIOTrue);
        return ASE_OK;
    }
    ASIOError stop() override {
        ++stops;
        return failStop ? ASE_HWMalfunction : ASE_OK;
    }
    ASIOError disposeBuffers() override {
        ++disposals;
        return ASE_OK;
    }
    ASIOError controlPanel() override {
        if (modeless) {
            panel = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"ASIO test panel",
                                    WS_POPUP | WS_VISIBLE, 0, 0, 0, 0, nullptr, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
            CHECK(panel.load());
        }
        ++panels;
        return ASE_OK;
    }
    ASIOError future(long, void*) override { return ASE_NotPresent; }
    ASIOError outputReady() override { return ASE_OK; }

    DeviceAccess access() {
        return {[] { return std::vector<HardwareInfo>{}; },
                {},
                {[this] {
                     std::vector<AsioDriver> drivers;
                     if (present) drivers.push_back({first, "Mock 1"});
                     drivers.push_back({second, "Mock 2"});
                     return drivers;
                 },
                 [this](const Id& id) {
                     CHECK(id == first || id == second);
                     AddRef();
                     return this;
                 }}};
    }
};
template <typename Fn> void eventually(Fn predicate) {
    for (int i = 0; i < 800; ++i) {
        if (predicate()) return;
        Sleep(5);
    }
    CHECK(false && "timed out");
}
template <typename Fn> void rejects(Fn operation) {
    try {
        operation();
    } catch (const GraphError&) {
        return;
    }
    CHECK(false && "expected GraphError");
}
struct Fixture {
    Driver driver;
    Engine engine;
    RenderClock clock{engine};
    Devices devices{engine.panic, driver.access(), &clock};
    Id mic, phones, single, monoOut;
    Graph graph;
    std::shared_ptr<Plan> plan;
    std::shared_ptr<Port> in, out;
    void poll() {
        eventually([&] { return devices.pollAsio(); });
    }
    Value status() { return devices.status()["asio"]; }
    Fixture() {
        devices.refresh();
        CHECK(driver.opens == 0);
        rejects([&] { devices.inspectAsio("unregistered", false); });
        devices.inspectAsio(first, false);
        poll();
        CHECK(driver.opens == 1 && driver.starts == 0 && driver.rates == 0 && !clock.externalFrames);
        auto msg = devices.status();
        for (const auto& d : *msg["devices"].getArray()) {
            const auto id = str(d["id"]);
            if (!id.starts_with("asio:")) continue;
            const bool source = d["kind"] == "source";
            CHECK(validAsioId(id, source ? Kind::source : Kind::destination));
            CHECK(asioDriverId(id) == first && d["name"].toString().contains("Mock 1"));
            CHECK(!d.hasProperty("systemDefault"));
            const bool one = int(d["channels"]) == 1;
            (source ? (one ? single : mic) : (one ? monoOut : phones)) = id;
        }
        CHECK(!mic.empty() && !phones.empty() && !single.empty() && !monoOut.empty());
        rejects([&] { devices.bind(mic, Kind::destination); });
        rejects([&] { devices.bind("asio:in:" + first + ":255:ee:ee", Kind::source); });
        rejects([&] { devices.bind("asio:in:" + first + ":0:gg", Kind::source); });
        in = devices.bind(mic, Kind::source);
        out = devices.bind(phones, Kind::destination);
        graph.nodes = {{"mic", Kind::source, clockRate, 2, mic},
                       {"mix", Kind::mixer},
                       {"phones", Kind::destination, clockRate, 2, phones}};
        graph.wires = {{"in", "mic", "mix"}, {"out", "mix", "phones"}};
    }
    void activate(int frames = 0, int rate = 48000) {
        plan = std::make_shared<Plan>(graph, [&](const Id& id, Kind k) { return devices.bind(id, k); });
        devices.activate(graph, Backend::cable, "a", {frames, rate});
        engine.publish(plan);
    }
    void duplex() {
        devices.resume(mic);
        devices.resume(phones);
        plan->attachPorts();
        poll();
        CHECK(in->ready && out->ready && clock.externalFrames);
    }
};

void disabledScene() {
    Fixture f;
    f.activate(128);
    f.duplex();
    const int starts = f.driver.starts;
    f.devices.activate(f.graph, Backend::none, "a", {128, 48000});
    CHECK(f.in->ready && f.out->ready && f.driver.starts == starts);
    const auto authorized = f.devices.startupState();
    f.devices.activate(f.graph, Backend::none, "a", {128, 48000, false});
    eventually([&] { return !f.driver.references && !f.clock.externalFrames; });
    CHECK(!f.in->ready && !f.out->ready && !f.status().hasProperty("frames"));
    CHECK(f.devices.restore(authorized));
    f.devices.refresh();
    rejects([&] { f.devices.inspectAsio(first, false); });
    rejects([&] { f.devices.inspectAsio(first, true); });
    rejects([&] { f.devices.resume(f.mic); });
    rejects([&] { f.devices.resumeAsio({f.mic, f.phones}); });
    const auto inventory = f.devices.status();
    for (const auto& row : *inventory["devices"].getArray())
        CHECK(!str(row["id"]).starts_with("asio:"));
    f.devices.activate(f.graph, Backend::none, "a", {128, 48000});
    CHECK(!f.in->opening && !f.out->opening && !f.in->ready && !f.out->ready && f.driver.starts == starts);
    f.duplex();
}

void formats() {
    for (int base : {0, 16})
        for (int format : {0, 1, 2, 3, 4, 8, 9, 10, 11}) {
            AsioPcm codec(base + format);
            uint8_t data[32]{};
            for (float v : {-1.f, -.17f, 0.f, .23f, .9f, 1.f, 2.f}) {
                codec.write(data + 1, 1, v);
                CHECK(std::abs(codec.read(data + 1, 1) - std::clamp(v, -1.f, 1.f)) < .00004f);
                CHECK(!data[0] && !data[1] && !data[17]);
            }
            codec.write(data + 1, 1, std::numeric_limits<float>::infinity());
            CHECK(!codec.read(data + 1, 1));
        }
    const unsigned char packed[]{0, 0, 0x80, 0, 0, 0x40};
    CHECK(AsioPcm(ASIOSTInt24LSB).read(packed, 0) == -1.f);
    CHECK(AsioPcm(ASIOSTInt24LSB).read(packed, 1) == .5f);
    const uint32_t aligned = 0x00c00000;
    CHECK(AsioPcm(ASIOSTInt32LSB24).read(&aligned, 0) == -.5f);
    rejects([] { AsioPcm unsupported(ASIOSTDSDInt8NER8); });
}

void rendering(int size) {
    Fixture f;
    auto& d = f.driver;
    f.activate(size);
    CHECK(!f.in->ready && !f.out->ready && !d.starts);
    f.devices.resume(f.mic);
    f.poll();
    CHECK(d.buffers.size() == 2 && d.buffers.front().isInput && !f.out->ready);
    f.duplex();
    const auto state = f.status();
    CHECK(int(state["frames"]) == size && int(state["outputLatency"]) == 2 * size);
    CHECK(d.rate == 48000 && d.rates == 1 && d.buffers.size() == 4);
    CHECK(d.references == 1 && d.starts == 2);
    rejects([&] { f.devices.inspectAsio(second, false); });
    inside = true;
    for (int i = 0; i < 16; ++i) d.callbacks.bufferSwitch(i % 2, ASIOTrue);
    inside = false;
    CHECK(!allocs && !frees);
    const auto now = f.engine.rendered.load();
    f.clock.tick(240);
    CHECK(f.engine.rendered == now);
    d.data[0][1].fill(.28f);
    d.data[1][1].fill(-.13f);
    d.data[0][1][0] = .83f;
    d.data[0][1][size - 1] = .75f;
    d.data[1][1][size - 1] = 2.f;
    d.callbacks.bufferSwitchTimeInfo(nullptr, 1, ASIOTrue);
    CHECK(f.engine.rendered == now + size);
    // No FIFO or extra quantum between the first input and first output.
    CHECK(d.data[3][1][0] == .83f && d.data[4][1][0] == -.13f);
    CHECK(d.data[3][1][size - 1] == .75f && d.data[4][1][size - 1] == 1.f);
    CHECK(f.plan->params("mic").meter.inputPeak[0] >= .83f);
    CHECK(!f.in->fifo.fill() && !f.out->fifo.fill());
    f.engine.panic = true;
    d.callbacks.bufferSwitch(1, ASIOTrue);
    for (int i = 0; i < size; ++i) CHECK(d.data[3][1][i] == 0 && d.data[4][1][i] == 0);
    f.engine.panic = false;
    f.devices.activate(f.graph, Backend::cable, "a", {size, 48000});
    CHECK(d.starts == 2 && f.out->ready);
    CHECK(d.callbacks.asioMessage(kAsioOverload, 0, nullptr, nullptr) == 1 && f.devices.errors() == 1);
    const auto saved = f.devices.startupState();
    f.devices.hold(f.mic);
    f.poll();
    CHECK(!f.in->ready && f.out->ready && d.buffers.size() == 2 && !d.buffers[0].isInput);
    d.callbacks.bufferSwitch(0, ASIOTrue);
    CHECK(!d.data[3][0][size - 1]);
    f.devices.hold(f.phones);
    eventually([&] { return !f.clock.externalFrames && !d.references; });
    const auto stopped = f.engine.rendered.load();
    f.clock.tick(240);
    CHECK(f.engine.rendered == stopped + 240);
    const int previous = d.starts;
    CHECK(f.devices.restore(saved));
    f.poll();
    CHECK(f.in->ready && f.out->ready && d.starts == previous + 1);
    f.devices.activate(f.graph, Backend::cable, "copy", {size, 48000});
    CHECK(!f.in->ready && !f.out->ready);
    f.devices.activate(f.graph, Backend::cable, "a", {size, 48000});
    f.poll();
    CHECK(f.out->ready && f.in->ready);
    f.devices.stopAll();
    CHECK(!d.references && d.disposals == d.created && d.stops == d.starts);
}

void selection() {
    Fixture f;
    auto& d = f.driver;
    f.devices.inspectAsio(first, true);
    f.poll();
    CHECK(d.panels == 1 && d.starts == 0 && d.rates == 0);
    auto other = f.phones;
    other.replace(other.find(first), first.size(), second);
    f.graph.nodes.push_back({"other", Kind::destination, clockRate, 2, other});
    f.graph.nodes.front().device = f.single;
    f.graph.nodes[2].device = f.monoOut;
    f.activate();
    f.devices.resume(f.single);
    f.devices.resume(f.monoOut);
    f.plan->attachPorts();
    f.poll();
    CHECK(d.buffers.size() == 2 && d.buffers[0].channelNum == 2 && d.buffers[1].channelNum == 2);
    for (int i = 0; i < 12; ++i) d.callbacks.bufferSwitch(0, ASIOTrue);
    CHECK(d.data[5][0][127] == .125f);
    rejects([&] { f.devices.resume(other); });
    CHECK(f.clock.externalFrames && !f.devices.bind(other, Kind::destination)->opening);
    d.present = false;
    f.devices.refresh();
    eventually([&] { return !d.references && !f.clock.externalFrames; });
    d.present = true;
    f.devices.refresh();
    CHECK(!f.devices.bind(f.single, Kind::source)->ready && !d.references);
}

void failures() {
    Fixture f;
    auto& d = f.driver;
    d.fault = true;
    f.devices.inspectAsio(first, false);
    f.poll();
    CHECK(f.status()["error"].toString().contains("init 0xC0000094") && !d.references);
    d.fault = false;
    f.activate(125);
    const auto failed = [&](const char* error) {
        f.devices.resume(f.mic);
        f.poll();
        CHECK(!f.clock.externalFrames && !f.in->ready && f.in->failed && !f.in->opening);
        CHECK(f.in->startupError.contains(Text::fromUTF8(error)));
    };
    failed("缓冲大小不可用");
    CHECK(!d.created);
    f.activate();
    d.rate = 44100;
    d.rejectRate = true;
    failed("指定采样率");
    d.rejectRate = false;
    d.driftOnOpen = true;
    failed("时钟或设备已变化");
    d.driftOnOpen = false;
    d.renameOnOpen = true;
    failed("重新绑定");
    d.renameOnOpen = d.renamed = false;
    d.invalidFormat = true;
    failed("采样格式");
    CHECK(!d.starts && d.disposals == d.created);
    d.invalidFormat = false;
    d.failStart = true;
    failed("启动失败");
    d.failStart = false;
    f.duplex();
    d.failStop = true;
    const int before = d.starts;
    f.devices.hold(f.mic);
    f.poll();
    CHECK(f.out->failed && !f.clock.externalFrames && d.starts == before && !d.references);
    CHECK(f.status()["error"].toString().contains("stop"));
    d.failStop = false;
    f.duplex();
    d.callbacks.sampleRateDidChange(44100);
    f.poll();
    CHECK(!f.clock.externalFrames && f.in->failed && f.out->failed && !f.out->ready);
    f.duplex();
    CHECK(d.callbacks.asioMessage(kAsioResetRequest, 0, nullptr, nullptr) == 1);
    f.poll();
    CHECK(!f.clock.externalFrames && !f.in->ready && f.out->failed);
    d.stalled = true;
    failed("回调超时");
    d.stalled = false;
    const int count = d.created;
    d.renamed = true;
    failed("重新绑定");
    CHECK(d.created == count);
    rejects([&] { f.devices.resume(f.mic); });
    CHECK(d.created == count && !d.references);
}

void driverSettings() {
    Fixture f;
    auto& d = f.driver;
    d.modeless = true;
    d.granularity = 16;
    f.devices.inspectAsio(first, true);
    eventually([&] { return d.panels == 1; });
    Sleep(70);
    CHECK(d.references == 1 && !f.devices.pollAsio() && bool(f.status()["busy"]));
    CHECK(PostMessageW(d.panel.load(), WM_CLOSE, 0, 0));
    f.poll();
    CHECK(!d.references && !IsWindow(d.panel.load()));
    f.activate(80);
    f.duplex();
    CHECK(d.size == 80 && int(f.status()["outputLatency"]) == 160);
    d.latencyAdjustment = 12;
    CHECK(d.callbacks.asioMessage(kAsioLatenciesChanged, 0, nullptr, nullptr) == 1);
    d.callbacks.bufferSwitch(1, ASIOTrue);
    f.poll();
    CHECK(int(f.status()["outputLatency"]) == 172 && f.in->ready);
    f.devices.activate(f.graph, Backend::cable, "copy", {80, 48000});
    CHECK(!f.in->ready && !f.out->ready);
    f.duplex();
    CHECK(d.callbacks.asioMessage(kAsioBufferSizeChange, 96, nullptr, nullptr) == 1);
    f.poll();
    CHECK(!f.out->ready && !f.in->ready && !f.clock.externalFrames);
    // A reset invalidates previous permissions for this interface, even
    // in scenes that were not active at the time.
    f.devices.activate(f.graph, Backend::cable, "a", {80, 48000});
    CHECK(!f.in->opening && !f.out->opening && !d.references);
}

void clockRates() {
    for (const int rate : asioRates) {
        Fixture f;
        auto& d = f.driver;
        d.rate = rate;
        d.rejectRate = true; // Word clock is set by the hardware.
        d.fixed = 197;
        f.activate(0, 0);
        f.duplex();
        CHECK(d.rates == 0 && d.size == 197 && int(f.status()["rate"]) == rate);
        CHECK(f.status().hasProperty("inputSrcMs") == (rate != clockRate));
        CHECK(d.callbacks.asioMessage(kAsioSupportsTimeInfo, 0, nullptr, nullptr) == 1);
        ASIOTime time{};
        time.timeInfo.flags = kSampleRateValid;
        time.timeInfo.sampleRate = rate;
        // Fixed, non-power-of-two periods must retain fractional position
        // across callbacks. DC levels should remain stable on both sides.
        const auto before = f.engine.rendered.load();
        for (int i = 0; i < 300; ++i) {
            inside = true;
            d.callbacks.bufferSwitchTimeInfo(&time, i % 2, ASIOTrue);
            inside = false;
            CHECK(!allocs && !frees);
            if (i > 20)
                for (int k = 0; k < d.size; ++k)
                    CHECK(std::abs(d.data[3][i % 2][k] - .125f) < .00002f &&
                          std::abs(d.data[4][i % 2][k] - .125f) < .00002f);
        }
        CHECK(std::abs(double(f.engine.rendered.load() - before) - 300. * 197 * clockRate / rate) < 1.);
        f.engine.panic = true;
        d.callbacks.bufferSwitch(0, ASIOTrue);
        for (int k = 0; k < d.size; ++k) CHECK(d.data[3][0][k] == 0 && d.data[4][0][k] == 0);
        f.engine.panic = false;
        time.timeInfo.flags |= kClockSourceChanged;
        d.callbacks.bufferSwitchTimeInfo(&time, 1, ASIOTrue);
        f.poll();
        CHECK(f.out->failed && !f.clock.externalFrames && !d.references);
    }
}

void multichannel() {
    Fixture f;
    auto& d = f.driver;
    d.channels = 16;
    d.groups = true;
    f.devices.inspectAsio(first, false);
    f.poll();
    const auto inventory = f.devices.status();
    const auto id = [&](Kind kind, int index, int count) {
        const Id prefix =
            (kind == Kind::source ? "asio:in:" : "asio:out:") + first + ":" + std::to_string(index) + ":";
        for (const auto& row : *inventory["devices"].getArray())
            if (str(row["id"]).starts_with(prefix) && int(row["channels"]) == count) return str(row["id"]);
        return Id{};
    };
    CHECK(id(Kind::source, 2, 2).empty()); // index 3 starts a separate group
    const auto input = id(Kind::source, 11, 1), left = id(Kind::source, 0, 1), both = id(Kind::source, 0, 2);
    const auto stereo = id(Kind::destination, 3, 2), overlap = id(Kind::destination, 4, 1);
    const auto out = id(Kind::destination, 15, 1);
    f.graph.nodes = {{"input", Kind::source, clockRate, 2, input},
                     {"left", Kind::source, clockRate, 2, left},
                     {"both", Kind::source, clockRate, 2, both},
                     {"solo", Kind::destination, clockRate, 2, out},
                     {"stereo", Kind::destination, clockRate, 2, stereo},
                     {"overlap", Kind::destination, clockRate, 2, overlap}};
    f.graph.wires = {{"a", "input", "solo"}, {"b", "both", "stereo"}};
    f.activate();
    for (const auto& device : {input, left, both, out, stereo}) f.devices.resume(device);
    f.plan->attachPorts();
    f.poll();
    CHECK(d.buffers.size() == 6);
    CHECK(d.buffers[0].channelNum == 0 && d.buffers[1].channelNum == 1 && d.buffers[2].channelNum == 11);
    CHECK(d.buffers[3].channelNum == 3 && d.buffers[4].channelNum == 4 && d.buffers[5].channelNum == 15);
    d.data[0][0].fill(.21f);
    d.data[1][0].fill(-.13f);
    d.data[11][0].fill(.37f);
    for (int i = 0; i < 10; ++i) d.callbacks.bufferSwitch(0, ASIOTrue);
    CHECK(d.data[16 + 3][0][0] == .21f && d.data[16 + 4][0][0] == -.13f && d.data[16 + 15][0][0] == .37f);
    const auto starts = d.starts.load();
    rejects([&] { f.devices.resume(overlap); });
    CHECK(d.starts == starts && f.clock.externalFrames &&
          !f.devices.bind(overlap, Kind::destination)->opening);
}

void independentClocks(int frames, int rate) {
    // One ASIO device clocks a separate 48 kHz in/out pair. The endpoint
    // wakes every 10 ms, regardless of how many graph slices the ASIO
    // callback processes at once.
    Fixture f;
    f.driver.rate = rate;
    f.graph.nodes.push_back({"usb", Kind::source, clockRate, 2, "capture:usb"});
    f.graph.nodes.push_back({"speakers", Kind::destination, clockRate, 2, "render:speakers"});
    f.graph.wires.push_back({"usb-monitor", "usb", "speakers"});
    f.activate(frames, 0);
    const auto usb = f.devices.bind("capture:usb", Kind::source);
    const auto speakers = f.devices.bind("render:speakers", Kind::destination);
    usb->fifo.setPeriod(480);
    speakers->fifo.setPeriod(480);
    f.duplex();
    usb->ready = speakers->ready = true;
    std::array<ClockFifo::Pair, 480> packet;
    packet.fill({.23f, -.12f});
    std::array<ClockFifo::Pair, 240> out;
    uint64_t pos = 0;
    for (int t = 0; t < 6000; ++t) {
        usb->fifo.push(packet.data(), 480);
        while (pos * clockRate <= uint64_t(t) * 480 * rate) {
            f.driver.callbacks.bufferSwitch(long((pos / frames) % 2), ASIOTrue);
            pos += frames;
        }
        for (int i = 0; i < 2; ++i) {
            speakers->fifo.take(out.data(), 240);
            if (t > 50) CHECK(out.front().l == .23f && out.back().r == -.12f);
        }
    }
    if (usb->fifo.errors || speakers->fifo.errors)
        std::cerr << frames << " @ " << rate << " independent endpoints (under/over): " << usb->fifo.underruns
                  << "/" << usb->fifo.overruns << " and " << speakers->fifo.underruns << "/"
                  << speakers->fifo.overruns << "\n";
    CHECK(!usb->fifo.errors && !speakers->fifo.errors);
}

void sessionRouting() {
    const auto root =
        File::getSpecialLocation(File::tempDirectory).getNonexistentChildFile("KotoaASIO", "", false);
    CHECK(root.createDirectory().wasOk());
    Driver d;
    auto io = d.access();
    io.enumerate = [] { return std::vector<HardwareInfo>{{"capture:fake", Kind::source, "Fake WASAPI"}}; };
    io.open = [](Port& port, const HardwareInfo& hardware) {
        port.boundEndpoint = hardware.id;
        port.ready = port.running = true;
    };
    Value inventory, ack, rejected;
    const auto receive = [&](const Value& message) {
        if (message["type"] == "devices") inventory = message;
        if (message["type"] == "ack") ack = message;
        if (message["type"] == "reject") rejected = message;
        CHECK(message["type"] != "error");
    };
    const auto active = [&](const Id& id) {
        for (const auto& row : *inventory["devices"].getArray())
            if (str(row["id"]) == id) return bool(row["active"]);
        return false;
    };
    auto scene = juce::JSON::parse(R"({
      "id":"live","backend":"cable","asioBuffer":64,"asioRate":48000,"nodes":[
        {"id":"in","kind":"source","channels":2,"rate":48000,"slots":[],"db":0,"mute":false},
        {"id":"out","kind":"destination","channels":2,"rate":48000,"slots":[],"db":0,"mute":false},
        {"id":"extra","kind":"source","device":"capture:fake","channels":2,"rate":48000,"slots":[],"db":0,"mute":false}],
      "wires":[{"id":"wire","from":"in","to":"out","tap":"post"}]
    })");
    const auto sync = [&](Session& session, int tx) {
        session.command(object({{"type", "sync"}, {"tx", tx}, {"scene", scene.clone()}}));
    };
    Id in, out;
    {
        Session session(root, receive, false, true, io);
        session.command(object({{"type", "ready"}}));
        CHECK(!d.opens);
        session.command(object({{"type", "inspectAsio"}, {"id", Text(first)}}));
        eventually([&] {
            session.tick();
            return !bool(inventory["asio"]["busy"]);
        });
        for (const auto& row : *inventory["devices"].getArray()) {
            const auto id = str(row["id"]);
            if (!id.starts_with("asio:") || int(row["channels"]) != 2) continue;
            (row["kind"] == "source" ? in : out) = id;
        }
        CHECK(!in.empty() && !out.empty());
        put(scene["nodes"].getArray()->getReference(0), "device", Text(in));
        put(scene["nodes"].getArray()->getReference(1), "device", Text(out));
        sync(session, 1);
        CHECK(int(ack["tx"]) == 1 && !d.starts);
        d.requireDuplex = true;
        const auto group = [&](const char* sceneId, const Id& destination, int tx) {
            auto ids = array();
            ids.append(Text(in));
            ids.append(Text(destination));
            session.command(object({{"type", "resumeAsio"}, {"sceneId", sceneId}, {"ids", ids}, {"tx", tx}}));
        };
        group("different", out, 20);
        CHECK(int(rejected["tx"]) == 20 && !d.created);
        group("live", "capture:fake", 21);
        CHECK(int(rejected["tx"]) == 21 && !d.created && !active("capture:fake"));
        group("live", out, 22);
        session.command(object({{"type", "resume"}, {"id", "capture:fake"}}));
        eventually([&] {
            session.tick();
            return active(in) && active(out);
        });
        CHECK(active("capture:fake") && int(inventory["asio"]["frames"]) == 64);
        CHECK(d.created == 1 && d.starts == 1);
        // Exercise the real session timer alongside manual hardware callbacks.
        d.callbacks.bufferSwitch(1, ASIOTrue);
        const auto base = session.frames();
        Sleep(35);
        CHECK(session.frames() == base);
        for (int i = 0; i < 16; ++i) d.callbacks.bufferSwitch(i % 2, ASIOTrue);
        CHECK(session.frames() == base + 16 * 64 && d.data[3][1][63] == .125f);
        put(scene, "asioRate", 47000);
        sync(session, 2);
        CHECK(int(rejected["tx"]) == 2);
        put(scene, "asioRate", 48000);
        put(scene, "asioBuffer", -1);
        sync(session, 3);
        CHECK(int(rejected["tx"]) == 3 && active(out));
        put(scene, "asioBuffer", 64);
        put(scene, "asioEnabled", "false");
        sync(session, 30);
        CHECK(int(rejected["tx"]) == 30 && active(out));
        put(scene, "asioEnabled", true);
        CHECK(session.shutdown() && !d.references);
    }
    const int before = d.starts;
    {
        Session safe(root, receive, true, true, io);
        safe.command(object({{"type", "ready"}}));
        sync(safe, 4);
        CHECK(int(ack["tx"]) == 4 && !active(out) && !bool(inventory["asio"]["busy"]));
        CHECK(safe.shutdown() && d.starts == before);
    }
    {
        Session restored(root, receive, false, true, io);
        restored.command(object({{"type", "ready"}}));
        sync(restored, 5);
        eventually([&] {
            restored.tick();
            return active(in) && active(out);
        });
        CHECK(d.starts == before + 1 && d.buffers.size() == 4);
        put(scene, "backend", "none");
        put(scene, "asioEnabled", false);
        sync(restored, 6);
        CHECK(int(ack["tx"]) == 6 && !active(in) && !active(out) && active("capture:fake"));
        eventually([&] { return !d.references; });
        put(scene, "asioEnabled", true);
        sync(restored, 7);
        CHECK(int(ack["tx"]) == 7 && !active(in) && !active(out) && active("capture:fake"));
        auto ids = array();
        ids.append(Text(in));
        ids.append(Text(out));
        restored.command(object({{"type", "resumeAsio"}, {"sceneId", "live"}, {"ids", ids}}));
        eventually([&] {
            restored.tick();
            return active(in) && active(out);
        });
        restored.command(object({{"type", "holdAsio"}}));
        CHECK(!active(in) && !active(out) && active("capture:fake"));
        eventually([&] { return !d.references; });
        const auto base = restored.frames();
        eventually([&] { return restored.frames() > base; });
        CHECK(restored.shutdown());
    }
    CHECK(juce::JSON::parse(root.getChildFile("connections.json"))["open"].size() == 1);
    CHECK(root.deleteRecursively());
}

void packets() {
    std::atomic<bool> panic{};
    Port sender("obs:1", Kind::destination, panic);
    obslink::Subscriber reader;
    sender.resume();
    CHECK(reader.connect(1));
    obslink::Audio rx;
    uint64_t stamp;
    Block audio;
    int pos = 0;
    for (int n : {64, 128, 512, 256}) {
        for (int i = 0; i < n; ++i) audio[0][i] = float(++pos) / 1024;
        sender.write(audio, n);
    }
    for (int i = 0; i < 4; ++i) {
        CHECK(reader.receive(rx, stamp));
        for (int j = 0; j < 240; ++j) CHECK(rx[j].left == float(i * 240 + j + 1) / 1024);
    }
    CHECK(!reader.receive(rx, stamp));
    sender.write(audio, 128);
    panic = true;
    sender.write(audio, 112);
    CHECK(reader.receive(rx, stamp));
    for (auto& f : rx) CHECK(f.left == 0 && f.right == 0);
    panic = false;
    sender.write(audio, 128);
    sender.shutdown();
    sender.resume();
    audio.clear(240);
    sender.write(audio, 112);
    CHECK(!reader.receive(rx, stamp));
    sender.write(audio, 128);
    CHECK(reader.receive(rx, stamp));
    for (auto& f : rx) CHECK(f.left == 0);
}
} // namespace
int main() {
    CHECK(SetEnvironmentVariableW(L"KOTOA_OBS_TEST_ID", std::to_wstring(obslink::nowNs()).c_str()));
    juce::ScopedJuceInitialiser_GUI init;
    formats();
    disabledScene();
    for (int frames : {32, 64, 128, 256, 512, 1024, 2048}) rendering(frames);
    selection();
    driverSettings();
    clockRates();
    multichannel();
    failures();
    independentClocks(128, 48000);
    independentClocks(512, 96000);
    independentClocks(1024, 48000);
    independentClocks(2048, 48000);
    independentClocks(2048, 44100);
    sessionRouting();
    packets();
    std::cout
        << "ASIO channels, clock, single-callback routing, guard, recovery and OBS packetization passed\n";
}
