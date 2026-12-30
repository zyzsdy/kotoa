// SPDX-License-Identifier: AGPL-3.0-only
// Opt-in only. Use a separate process with an exact registered driver name.
// No graph wires, files, plug-ins or OBS. Emergency mute is always engaged.
#include "Devices.h"
#include <cstdio>

using namespace kotoa;
int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::puts("asio_probe --inspect \"driver name\"\n"
                  "asio_probe --silent-output|--silent-input|--silent-duplex \"driver name\" frames seconds "
                  "[rate]");
        return 2;
    }
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const Text mode(argv[1]);
    const bool input = mode == "--silent-input" || mode == "--silent-duplex";
    const bool output = mode == "--silent-output" || mode == "--silent-duplex";
    const bool inspect = mode == "--inspect";
    if (inspect ? argc != 3 : ((argc != 5 && argc != 6) || (!input && !output))) return 2;
    const int rate = argc == 6 ? Text(argv[5]).getIntValue() : 0;
    if (argc == 6 && (Text(rate) != argv[5] ||
                      std::find(std::begin(asioRates), std::end(asioRates), rate) == std::end(asioRates)))
        return 2;
    const int frames = inspect ? 0 : Text(argv[3]).getIntValue();
    const int seconds = inspect ? 0 : Text(argv[4]).getIntValue();
    if (!inspect && (frames < 0 || frames > 2048 || seconds < 2 || seconds > 120 || Text(frames) != argv[3] ||
                     Text(seconds) != argv[4]))
        return 2;
    juce::ScopedJuceInitialiser_GUI init;
    Engine engine;
    engine.panic = true;
    RenderClock clock(engine);
    DeviceAccess io;
    io.enumerate = [] { return std::vector<HardwareInfo>{}; };
    Devices devices(engine.panic, io, &clock);
    devices.refresh();
    Id driver;
    for (const auto& d : AsioHost::enumerate()) {
        if (d.name != argv[2]) continue;
        if (!driver.empty()) return 2;
        driver = d.id;
    }
    if (driver.empty()) {
        std::puts("Exact driver not found.");
        return 2;
    }
    const auto wait = [&] {
        for (int i = 0; i < 1000; ++i) {
            if (devices.pollAsio()) return true;
            Sleep(10);
        }
        std::puts("ASIO request timed out");
        return false;
    };
    try {
        devices.inspectAsio(driver, false);
        if (!wait()) return 1;
        const auto inventory = devices.status();
        const auto& asio = inventory["asio"];
        if (asio["error"].toString().isNotEmpty()) {
            std::puts(json(asio["error"]).toRawUTF8());
            return 1;
        }
        for (const auto& d : *asio["drivers"].getArray())
            if (str(d["id"]) == driver) std::puts(json(d).toRawUTF8());
        Graph graph;
        bool haveIn = false, haveOut = false;
        for (const auto& d : *inventory["devices"].getArray()) {
            const auto id = str(d["id"]);
            if (!id.starts_with("asio:")) continue;
            const bool source = d["kind"] == "source";
            const auto kind = source ? Kind::source : Kind::destination;
            if (!validAsioId(id, kind)) throw GraphError("Invalid discovered id: " + id);
            std::printf("%s %s\n", source ? "input" : "output", d["name"].toString().toRawUTF8());
            if (source ? !input || haveIn : !output || haveOut) continue;
            graph.nodes.push_back({source ? "in" : "out", kind, clockRate, 2, id});
            (source ? haveIn : haveOut) = true;
        }
        std::fflush(stdout);
        if (inspect) return 0;
        if (input != haveIn || output != haveOut) throw GraphError("Requested direction unavailable");
        auto plan =
            std::make_shared<Plan>(graph, [&](const Id& id, Kind kind) { return devices.bind(id, kind); });
        devices.activate(graph, Backend::cable, "probe", {frames, rate});
        std::vector<Id> group;
        for (const auto& node : graph.nodes) group.push_back(node.device);
        devices.resumeAsio(group);
        plan->attachPorts();
        engine.publish(plan);
        if (!wait()) return 1;
        const auto state = devices.status()["asio"];
        const auto latency = [&](const char* name) {
            return state.hasProperty(name) ? int(state[name]) : -1;
        };
        std::printf("rate=%d frames=%d inputLatency=%d outputLatency=%d error=%s\n", int(state["rate"]),
                    int(state["frames"]), latency("inputLatency"), latency("outputLatency"),
                    json(state["error"]).toRawUTF8());
        if (!state.hasProperty("frames") || !clock.externalFrames || state["error"].toString().isNotEmpty())
            return 1;
        const auto start = obslink::nowNs();
        const auto first = engine.rendered.load();
        while (obslink::nowNs() - start < uint64_t(seconds) * 1000000000) {
            if (devices.pollAsio() && !clock.externalFrames) {
                std::puts(json(devices.status()["asio"]["error"]).toRawUTF8());
                return 1;
            }
            Sleep(10);
        }
        const double elapsed = double(obslink::nowNs() - start) / 1.e9;
        const auto rendered = engine.rendered.load() - first;
        const double fps = rendered / elapsed;
        const auto count =
            std::llround(double(rendered) * int(state["rate"]) / clockRate / int(state["frames"]));
        std::printf("elapsed=%.3f engineFrames=%llu callbacks=%lld engineFps=%.2f late=%u xruns=%u\n",
                    elapsed, rendered, count, fps, clock.late.load(), devices.errors());
        devices.stopAll();
        return std::abs(fps - clockRate) < clockRate * .04 ? 0 : 1;
    } catch (const std::exception& error) {
        std::puts(error.what());
        return 1;
    }
}
