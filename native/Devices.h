// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Common.h"
#include "Asio.h"
#include "ClockFifo.h"
#include "Transport.h"
#include "AudioLink.h"
#include "ProcessCapture.h"
#include <set>

namespace kotoa {
// Numeric values are persisted in connections.json.
enum class Backend { cable, banana, native, none };
enum class EndpointRole { regular, cableSend, cableOther, voicemeeter };
// One stream per MMDevice endpoint, even when the canvas has multiple
// references. Missing = shared. Zero requests the driver's minimum period.
using WasapiPeriods = std::map<Id, int>;
inline bool validExclusivePeriod(int ms) noexcept {
    return ms == 0 || ms == 5 || ms == 10 || ms == 20;
}
EndpointRole classifyEndpoint(Kind, const Text& association, const Text& adapter, const Text& description,
                              const Text& name);
struct DeviceFormat {
    unsigned rate{}, channels{};
    static DeviceFormat fromBlob(const void* data, std::size_t bytes) noexcept;
    bool known() const noexcept { return rate && channels; }
    unsigned clientChannels() const noexcept { return std::min(channels, 2u); }
    // WASAPI converts multichannel endpoints to the requested stereo client.
    // A mono input has one sample per frame. Keep it at unity in both ears.
    ClockFifo::Pair readClientFrame(const float* frame) const noexcept {
        return {frame[0], channels == 1 ? frame[0] : frame[1]};
    }
    void writeClientFrame(float* frame, ClockFifo::Pair pair) const noexcept {
        if (channels == 1)
            frame[0] = .5f * (pair.l + pair.r);
        else {
            frame[0] = pair.l;
            frame[1] = pair.r;
        }
    }
};
struct HardwareInfo {
    Id id;
    Kind kind;
    Text name;
    EndpointRole role = EndpointRole::regular;
    DWORD pid{};
    uint64_t created{};
    bool playing{}, systemDefault{};
    DeviceFormat format;
    bool canUseExclusive() const {
        return role == EndpointRole::regular && !pid &&
               (kind == Kind::source ? id.starts_with("capture:") : id.starts_with("render:"));
    }
    bool managed(Backend mode) const {
        return (mode == Backend::cable &&
                (role == EndpointRole::cableSend || role == EndpointRole::cableOther)) ||
               (mode == Backend::banana && role == EndpointRole::voicemeeter);
    }
    bool usableDefault(Backend mode) const {
        // The user's Windows recording device can be a Voicemeeter mix.
        // Never feed a managed route back into itself or send the monitor
        // mix to a known virtual cable without the user's explicit choice.
        return systemDefault && !managed(mode) && (kind == Kind::source || role == EndpointRole::regular);
    }
};
std::vector<HardwareInfo> appEndpoints(const std::vector<AppTarget>& apps,
                                       const std::vector<HardwareInfo>& previous,
                                       const std::set<Id>& selected);

class Port final : public Endpoint {
  public:
    Port(Id, Kind, std::atomic<bool>& panic, RenderClock* clock = nullptr);
    ~Port() override;
    void read(Block& input, int frames, std::uint64_t clock) noexcept override;
    void write(const Block& output, int frames) noexcept override;
    void shutdown();
    void resume(HardwareInfo target = {});
    bool isVirtual() const noexcept { return index >= 0; }
    int index = -1;
    int obsBus = 0;
    bool isApp() const { return id.starts_with("process:"); }
    bool isAsio() const { return id.starts_with("asio:"); }
    Block* asioBlock = nullptr; // Render owner only, scoped to one ASIO slice.
    DWORD appPid{};
    uint64_t appBirth{};
    Id boundEndpoint;
    Text startupError;
    int exclusiveMs = -1; // Only changed on the control thread with the worker stopped.
    std::atomic<unsigned> periodFrames{}, streamBits{};
    std::atomic<bool> floatingPoint{};
    std::atomic<int> streamLatencyUs{-1};
    std::atomic<DeviceFormat> mixFormat{};
    std::atomic<unsigned> inputRate{clockRate};
    std::atomic<unsigned> initialGap{};
    Id id;
    Kind kind;
    bool disconnected = false; // Control thread only. Never resume after replug.
    RenderClock* const renderClock;
    ClockFifo fifo;
    std::atomic<bool> running{}, failed{}, opening{}, flushOutput{};
    std::atomic<unsigned> code{};
    std::atomic<bool>& panic;

  private:
    std::jthread worker;
    std::atomic<bool> flushInput{};
    std::unique_ptr<obslink::Publisher> publisher;
    Block obsPacket;
    int obsFill{};
    uint64_t obsConnection{};
    void wasapi(std::stop_token stop, const HardwareInfo& device);
};

// Keep endpoint discovery and opening separate so that preparing a scene
// never starts capture. Integration tests can supply isolated devices.
struct DeviceAccess {
    std::function<std::vector<HardwareInfo>()> enumerate;
    std::function<void(Port&, const HardwareInfo&)> open;
    AsioAccess asio;
};

class Devices {
  public:
    explicit Devices(std::atomic<bool>& p, DeviceAccess io = {}, RenderClock* render = nullptr)
        : panic(p), access(std::move(io)), clock(render), asio(render, std::move(access.asio)) {}
    ~Devices();
    static std::vector<HardwareInfo> enumerate();
    std::shared_ptr<Port> bind(const Id& id, Kind kind);
    void activate(const Graph& graph, Backend mode, const Id& scene = {}, AsioConfig config = {},
                  const WasapiPeriods& exclusive = {});
    bool configureWasapi(const WasapiPeriods& exclusive);
    int exclusivePeriod(const Id& id) const;
    void inspectAsio(const Id& driver, bool panel) {
        if (!asioConfig.enabled) throw GraphError("当前场景已关闭 ASIO");
        asio.inspect(driver, panel);
    }
    bool pollAsio();
    AsioConfig asioConfig;
    void refresh();
    void resume(const Id& device);
    void resumeAsio(const std::vector<Id>& devices);
    void hold(const Id& device);
    void holdAsio();
    void holdAll();
    Value status() const;
    Value startupState() const;
    bool restore(const Value& previous);
    void forget(const Id& scene) { remembered.erase(scene); }
    unsigned errors() const;
    void stopAll();
    bool live = false;
    Backend backend = Backend::cable;

  private:
    std::atomic<bool>& panic;
    DeviceAccess access;
    RenderClock* clock;
    AsioHost asio;
    void syncAsio();
    struct Binding {
        Id endpoint;
        DWORD pid;
        uint64_t created;
        int exclusiveMs = -1;
    };
    struct Connections {
        Backend mode;
        std::map<Id, Binding> open;
    };
    Id activeScene;
    std::map<Id, Connections> remembered;
    Connections connections() const;
    bool matches(const Id&, const Binding&, Backend) const;
    void reopen(const Connections&);
    void forgetDisconnected();
    std::vector<HardwareInfo> hardware;
    std::map<Id, std::shared_ptr<Port>> ports;
    std::array<std::shared_ptr<Port>, 8> virtuals{};
    std::atomic<bool> connected{}, bridgeFailed{};
    std::atomic<unsigned> driverDrops{};
    bool installed = false, hasBanana = false;
    const HardwareInfo* cable() const;
    std::atomic<int> bananaError{};
    std::atomic<bool> launching{};
    std::jthread bridge;
    std::set<Id> selected;
    void runBridge(std::stop_token stop);
    void runBanana(std::stop_token stop);
    void closeBridge();
    void closeIdleBridge();
};
} // namespace kotoa
