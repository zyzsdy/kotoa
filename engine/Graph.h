// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Dsp.h"
#include "Loudness.h"
#include <functional>
#include <stdexcept>
#include <unordered_map>

namespace kotoa {
enum class Kind { source, mixer, destination };
struct Node {
    Id id;
    Kind kind = Kind::mixer;
    int rate = clockRate;
    int channels = 2;
    Id device;
    float db = 0;
    bool mute = false;
    std::vector<Slot> slots;
    float pan = 0, width = 0;
    bool swap = false, invert = false, bypass = false;
    ChannelMode channelMode = ChannelMode::automatic;
    bool solo = false;
};

void validateNode(const Node&);

struct Wire {
    Id id, from, to;
    // post = post-fader, pre = pre-fader, raw = pre-FX, after:<instance> = mid-FX.
    Id tap = "post";
    Id plugin;
    int bus = 0;
    float sendLevel = 1.f; // Linear amplitude, independent of tap and fader.
};

constexpr int maxWires = 2048;
struct Graph {
    std::vector<Node> nodes;
    std::vector<Wire> wires;
    Id loudnessSource;
};

struct GraphError : std::runtime_error {
    std::vector<Id> path;
    explicit GraphError(const std::string& what, std::vector<Id> ids = {})
        : std::runtime_error(what), path(std::move(ids)) {}
};

// Endpoint objects are keyed by stable device ID, shared by all references and
// both render plans during a transition. The render thread owns all block data.
struct Endpoint {
    virtual ~Endpoint() = default;
    virtual void read(Block&, int, std::uint64_t) noexcept {}
    virtual void write(const Block&, int) noexcept {}
    std::atomic<bool> ready{true};
    // An old graph may still be fading out when another scene opens this
    // device. Only graphs attached to this exact connection may use it.
    std::atomic<std::uint64_t> connection{};

  private:
    friend class Plan;
    std::uint64_t started = UINT64_MAX, committed = UINT64_MAX, lastConnection = UINT64_MAX;
    Block data;
    Ramp open;
    void begin(Kind kind, int frames, std::uint64_t tick) noexcept;
    std::array<float, 2> tail{};
    void finish(int frames, std::uint64_t tick, bool panic, bool smooth) noexcept;
};

using Connect = std::function<std::shared_ptr<Endpoint>(const Id&, Kind)>;
using Instantiate = std::function<std::shared_ptr<Effect>(Slot&, int, int)>;

struct Parameters {
    std::atomic<float> db{0};
    std::atomic<bool> mute{false};
    std::atomic<float> pan{}, width{};
    std::atomic<bool> swap{}, invert{}, bypass{};
    std::atomic<ChannelMode> channelMode{ChannelMode::automatic};
    void set(const Node&) noexcept;
    Meter meter;
};

struct Processor {
    std::shared_ptr<Effect> effect;
    std::vector<Auxiliary> aux;
    std::atomic<bool> bypass{false};
    Ramp wet;
    Block dry;
    DelayLine alignMain, alignDry, alignDirect;
    float run(Block& block, int n, int rate, int channels) noexcept;
};

class Plan {
  public:
    Plan(Graph graph, const Connect& connect, const Instantiate& instantiate = builtin);
    ~Plan();
    Plan(const Plan&) = delete;
    const Graph& config() const noexcept { return graph; }
    Parameters& params(const Id& node) const;
    Processor& plugin(const Id& slot) const;
    // Conservative path length in milliseconds. Does not include device buffering.
    double latency(const Id& node) const;
    int wireDelay(const Id& wire) const;
    bool structurallyEqual(const Graph& next) const;
    void setControls(const Graph& next, bool recall = false);
    void attachPorts() noexcept;
    void resetLoudness() noexcept;
    const LoudnessFrame* loudness() noexcept;

  private:
    friend class Engine;
    struct Stage;
    struct Send;
    Graph graph;
    std::vector<std::unique_ptr<Stage>> stages;
    std::vector<Stage*> order;
    std::unordered_map<Id, Stage*> nodeById;
    std::unordered_map<Id, Processor*> slotById;
    std::unordered_map<Id, int> wireDelays;
    ControlExchange<std::array<float, maxWires>> sendLevels;
    struct Target {
        Stage* stage = nullptr;
        unsigned generation = 0;
    };
    ControlExchange<Target> targets;
    Target selected; // Control thread only.
    Loudness monitor;
    unsigned measuring = 0;
    bool available = false;
    std::uint64_t monitoredConnection = 0;
    void selectLoudness(const Id&, bool reset);
    void measureLoudness() noexcept;
    void setSends(const Graph&, bool recall);
    std::uint64_t nextTick = UINT64_MAX;
    void render(std::uint64_t clock, int frames, int progress, bool leaving, bool panic) noexcept;
    void commit(std::uint64_t clock, int frames, bool panic, bool smooth = false) noexcept;
    void drain(std::uint64_t clock, int frames, bool panic) noexcept;
};

// One control thread publishes fully initialised plans. Exactly one render
// thread consumes them. No locks, destruction or allocation in process().
class Engine {
  public:
    Engine() = default;
    Engine(const Engine&) = delete;
    ~Engine(); // join the audio thread first
    Plan* publish(std::shared_ptr<Plan>);
    // Only the control thread can wait. While the control thread transfers
    // plug-in state, the callback services ports without entering the rack.
    class Edit {
      public:
        explicit Edit(Engine&);
        Edit(const Edit&) = delete;
        ~Edit();
        void replace(std::shared_ptr<Plan>);

      private:
        Engine& engine;
    };
    void collect();
    void process(int frames) noexcept;
    std::atomic<bool> panic{false};
    std::atomic<std::uint64_t> rendered{0};

  private:
    // A cached plan can be pending again while its previous publication is
    // still in the fade or retirement queue. Only the control thread ever
    // creates/destroys a publication or changes a reference count.
    struct Publication {
        std::shared_ptr<Plan> plan;
        Publication* retiredNext = nullptr;
    };
    void retire(Publication*) noexcept;
    std::atomic_flag processing{};
    bool replace = false;
    bool interrupted = false;
    std::atomic<Publication*> pending{}, retired{};
    Publication* current = nullptr;
    Publication* old = nullptr;
    int progress = 0;
};
} // namespace kotoa
