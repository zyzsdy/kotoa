// SPDX-License-Identifier: AGPL-3.0-only
#include "Graph.h"
#include <chrono>
#include <set>
#include <thread>
#include <tuple>

namespace kotoa {
namespace {
constexpr int postFader = -1, preFader = -2;
void validateControl(const Node& n) {
    if (!std::isfinite(n.db) || n.db < -60 || n.db > 12) throw GraphError("推子超出范围", {n.id});
    if (n.solo && n.kind != Kind::mixer) throw GraphError("独奏设置无效", {n.id});
    if (!(std::abs(n.pan) <= 100 && std::abs(n.width) <= 100) ||
        (n.kind != Kind::mixer && (n.pan || n.width || n.swap || n.invert || n.bypass)))
        throw GraphError("混音器声相或直通参数无效", {n.id});
    if (n.channelMode < ChannelMode::automatic || n.channelMode > ChannelMode::right ||
        (n.channelMode != ChannelMode::automatic && n.kind == Kind::mixer))
        throw GraphError("设备声道模式无效", {n.id});
    for (const auto& slot : n.slots)
        if (!validParams(slot.type, slot.params)) throw GraphError("内置插件参数无效", {n.id});
}
void validateLevel(const Wire& w) {
    if (!(w.sendLevel >= 0 && w.sendLevel <= 1)) throw GraphError("发送量超出范围", {w.from, w.to});
}
void requireId(const Id& id) {
    if (id.empty() || id.size() > 256) throw GraphError("标识为空或过长");
}
} // namespace

void Parameters::set(const Node& n) noexcept {
    db = n.db;
    mute = n.mute;
    pan = n.pan;
    width = n.width;
    swap = n.swap;
    invert = n.invert;
    bypass = n.bypass;
    channelMode = n.channelMode;
}

void Endpoint::begin(Kind kind, int frames, std::uint64_t tick) noexcept {
    if (started == tick) return;
    started = tick;
    if (const auto active = connection.load(); lastConnection != active) {
        lastConnection = active;
        tail = {};
        open = Ramp{};
    }
    data.clear(frames);
    if (kind == Kind::source && ready.load()) {
        read(data, frames, tick);
        open.set(1, fadeFrames);
        for (int i = 0; i < frames; ++i) {
            const float scale = open.next();
            for (int c = 0; c < 2; ++c) {
                float& x = data[c][i];
                x = std::isfinite(x) ? x * scale : 0.f;
            }
        }
    } else if (!ready.load())
        open = Ramp{};
}

void Endpoint::finish(int frames, std::uint64_t tick, bool panic, bool smooth) noexcept {
    if (committed == tick) return;
    committed = tick;
    const bool live = ready.load() && lastConnection == connection.load() && !panic;
    if (!live) {
        data.clear(frames);
        open = Ramp{};
    } else {
        open.set(1.f, fadeFrames);
        for (int i = 0; i < frames; ++i) {
            const float scale = open.next();
            for (int c = 0; c < 2; ++c) {
                float& x = data[c][i];
                x = std::isfinite(x) ? scale * x : 0.f;
                // A shared processor cannot render the old and new scene
                // simultaneously. Smooth the boundary from the last sample.
                if (smooth && i < 48) x = std::lerp(tail[c], x, float(i + 1) / std::min(frames, 48));
            }
        }
    }
    for (int c = 0; c < 2; ++c) tail[c] = data[c][frames - 1];
    write(data, frames);
}

float Processor::run(Block& block, int n, int rate, int channels) noexcept {
    if (!effect || !n) return 0.f;
    alignMain.apply(block, n);
    wet.set(bypass.load(std::memory_order_relaxed) ? 0.f : 1.f, rate / 100);
    if (effect->failed() || (!wet.left && wet.value == 0)) {
        alignDry.apply(block, n);
        return 0.f;
    }
    for (int c = 0; c < 2; ++c) std::copy_n(block[c].data(), n, dry[c].data());
    alignDry.apply(dry, n);
    effect->process(block, n, aux);
    const bool failed = effect->failed();
    for (int i = 0; i < n; ++i) {
        const float mix = failed ? 0.f : wet.next();
        for (int c = 0; c < channels; ++c) {
            const float x = block[c][i];
            block[c][i] = std::isfinite(x) ? (mix == 1.f ? x : std::lerp(dry[c][i], x, mix)) : 0.f;
        }
        if (channels == 1) block[1][i] = block[0][i];
    }
    return effect->reduction() * wet.value;
}

struct Plan::Send {
    size_t index;
    Stage* to;
    Block* target;
    int channels;
    int point;
    int auxSlot;
    Converter converter;
    double arrival = 0;
    DelayLine compensation;
    Ramp level{1.f};

    void addScaled(const Block& input, int frames) noexcept {
        if (!level.left) {
            if (level.value == 0.f) return;
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < frames; ++i) (*target)[c][i] += input[c][i] * level.value;
            return;
        }
        for (int i = 0; i < frames; ++i) {
            const float scale = level.next();
            for (int c = 0; c < 2; ++c) (*target)[c][i] += input[c][i] * scale;
        }
    }
};
struct Plan::Stage {
    const Node* spec;
    Parameters controls;
    Ramp fader, audible, processing;
    StereoControl stereo;
    std::shared_ptr<Endpoint> port;
    std::atomic<std::uint64_t> connection{};
    bool attached = false;
    Block main, direct, tapped;
    Channel wet{};
    int insertDelay = 0, prime = 0;
    bool running = true, blending = false;
    std::vector<std::unique_ptr<Processor>> rack;
    std::vector<Send> sends;
    bool feedsSolo = false, fromSolo = false; // Control thread only.
    int frames = 0, mark = 0;
    double arrival = 0, delay = 0;
    std::vector<double> auxDelay;

    StereoMatrix matrix() const noexcept {
        if (spec->kind == Kind::mixer)
            return StereoMatrix::mixer(controls.pan, controls.width, controls.swap, controls.invert);
        // Older graphs can request a one-channel device bus. An explicit
        // side selection must still see the two samples before any fold.
        const auto mode = controls.channelMode.load();
        return StereoMatrix::channels(mode == ChannelMode::automatic && spec->channels == 1 ? ChannelMode::sum
                                                                                            : mode);
    }
    // Samples from the previous timeline must not leak out of alignment or SRC buffers.
    void resume() noexcept {
        prime = insertDelay;
        for (auto& fx : rack) {
            fx->alignMain.reset();
            fx->alignDry.reset();
            fx->alignDirect.reset();
        }
        for (auto& w : sends) {
            w.converter.reset();
            w.compensation.reset();
        }
    }
    void beginMixer() noexcept {
        const bool bypass = controls.bypass.load();
        processing.set(bypass ? 0.f : 1.f, spec->rate / 100);
        running = !bypass || processing.value != 0;
        // Warm up latent inserts after sleeping, so an old buffered signal
        // cannot reach the output when the user turns processing back on.
        if (!running) prime = insertDelay;
        blending = running && (processing.left || prime);
        for (int i = 0; i < frames; ++i) {
            direct[0][i] = main[0][i];
            direct[1][i] = main[1][i];
            if (spec->channels == 1) main[0][i] = main[1][i] = .5f * (direct[0][i] + direct[1][i]);
            if (running && prime) {
                --prime;
                wet[i] = 0.f;
            } else
                wet[i] = processing.next();
        }
    }
    void finishFader() noexcept {
        fader.set(gain(controls.db), spec->rate / 100);
        audible.set(controls.mute ? 0.f : 1.f, spec->rate / 100);
        for (int i = 0; i < frames; ++i) {
            const float level = fader.next(), output = audible.next();
            for (int c = 0; c < 2; ++c) {
                const float value = main[c][i] * level;
                main[c][i] = output * (!running   ? direct[c][i]
                                       : blending ? std::lerp(direct[c][i], value, wet[i])
                                                  : value);
            }
        }
    }
    void send(int point, std::uint64_t tick, std::span<const float> levels) noexcept {
        const Block* signal = point != postFader && !running ? &direct : &main;
        for (auto& w : sends)
            if (w.point == point) {
                // Crossfade once at each tap, never once per insert. Two
                // opposite gain changes in a rack must not create a level spike.
                if (point != postFader && blending && signal == &main) {
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < frames; ++i)
                            tapped[c][i] = std::lerp(direct[c][i], main[c][i], wet[i]);
                    signal = &tapped;
                }
                w.level.set(levels[w.index], w.to->spec->rate / 100);
                if (!w.compensation.frames() && !w.level.left && w.level.value == 1.f) {
                    w.converter.add(*signal, frames, *w.target, w.to->frames, w.channels, tick);
                } else if (!w.compensation.frames() && w.channels == 2 && spec->rate == w.to->spec->rate) {
                    // An ordinary stereo send needs no conversion or scratch buffer.
                    w.addScaled(*signal, frames);
                } else {
                    // Keep SRC and alignment history running even at zero. Scale only
                    // this contribution, never the tap shared by other sends or the sum.
                    Block converted;
                    w.converter.add(*signal, frames, converted, w.to->frames, w.channels, tick);
                    w.compensation.apply(converted, w.to->frames);
                    w.addScaled(converted, w.to->frames);
                }
            }
    }
};

void validateNode(const Node& n) {
    requireId(n.id);
    validateControl(n);
    if ((n.rate != 44100 && n.rate != clockRate) || (n.channels != 1 && n.channels != 2) ||
        (n.kind != Kind::mixer && (n.rate != clockRate || n.device.empty() || !n.slots.empty())) ||
        n.slots.size() > 64)
        throw GraphError("节点格式无效", {n.id});
    for (const auto& slot : n.slots) {
        requireId(slot.id);
        if (slot.buses.size() > 16) throw GraphError("辅助总线过多", {n.id});
        std::set<int> ids;
        for (const auto& b : slot.buses)
            if (b.index < 1 || b.index > 64 || (b.channels != 1 && b.channels != 2) ||
                !ids.insert(b.index).second)
                throw GraphError("辅助总线无效", {n.id});
    }
}

Plan::~Plan() = default;
Plan::Plan(Graph input, const Connect& connect, const Instantiate& instantiate) : graph(std::move(input)) {
    if (graph.nodes.size() > 256 || graph.wires.size() > maxWires) throw GraphError("超出音频处理容量");
    std::unordered_map<Id, std::pair<Kind, std::shared_ptr<Endpoint>>> ports;
    for (auto& n : graph.nodes) {
        validateNode(n);
        if (nodeById.contains(n.id)) throw GraphError("重复节点", {n.id});
        auto& s = *stages.emplace_back(std::make_unique<Stage>());
        nodeById.emplace(n.id, &s);
        s.spec = &n;
        s.controls.set(n);
        s.fader = Ramp(gain(n.db));
        s.audible = Ramp(n.mute ? 0.f : 1.f);
        s.processing = Ramp(n.bypass ? 0.f : 1.f);
        s.stereo = StereoControl(s.matrix());
        if (n.kind != Kind::mixer) {
            auto [it, added] = ports.try_emplace(n.device, n.kind, nullptr);
            if (added) it->second.second = connect(n.device, n.kind);
            if (it->second.first != n.kind || !it->second.second)
                throw GraphError("设备方向或绑定无效", {n.id});
            s.port = it->second.second;
            s.connection = s.port->connection.load();
        }
        for (auto& slot : n.slots) {
            if (slotById.contains(slot.id)) throw GraphError("重复插件实例", {n.id});
            auto& fx = *s.rack.emplace_back(std::make_unique<Processor>());
            slotById.emplace(slot.id, &fx);
            fx.bypass = slot.bypass;
            fx.wet = Ramp(slot.bypass ? 0.f : 1.f);
            fx.effect = instantiate(slot, n.rate, n.channels);
            if (!fx.effect && slot.error.empty()) slot.error = "缺失插件";
            for (const auto& b : slot.buses) fx.aux.push_back({b.index, b.channels});
            s.auxDelay.push_back(0);
        }
    }

    std::set<Id> wireIds;
    std::set<std::tuple<Id, Id, Id, Id, int>> edges;
    for (size_t index = 0; index < graph.wires.size(); ++index) {
        const auto& w = graph.wires[index];
        requireId(w.id);
        validateLevel(w);
        if (!wireIds.insert(w.id).second || !edges.emplace(w.from, w.to, w.tap, w.plugin, w.bus).second)
            throw GraphError("重复连线", {w.from, w.to});
        if (!nodeById.contains(w.from) || !nodeById.contains(w.to))
            throw GraphError("连线端点不存在", {w.from, w.to});
        auto& a = *nodeById.at(w.from);
        auto& b = *nodeById.at(w.to);
        if (a.spec->kind == Kind::destination || b.spec->kind == Kind::source ||
            (a.spec->kind != Kind::mixer && w.tap != "post"))
            throw GraphError("端口方向无效", {w.from, w.to});
        int point = postFader;
        if (w.tap == "raw")
            point = 0;
        else if (w.tap == "pre")
            point = preFader;
        else if (w.tap != "post") {
            for (int i = 0; i < int(a.rack.size()); ++i)
                if (w.tap == "after:" + a.spec->slots[i].id) point = i + 1;
            if (point < 0) throw GraphError("取点插件不存在", {w.from});
        }
        Block* target = &b.main;
        // Keep both sides until the receiving strip can choose a channel
        // or split off its direct path. Auxiliary buses keep their layout.
        int channels = 2, auxSlot = -1;
        if (!w.plugin.empty() || w.bus) {
            for (int i = 0; i < int(b.rack.size()); ++i) {
                if (b.spec->slots[i].id != w.plugin) continue;
                for (auto& aux : b.rack[i]->aux)
                    if (aux.index == w.bus) {
                        target = &aux.buffer;
                        aux.connected = true;
                        channels = aux.channels;
                        auxSlot = i;
                    }
            }
            if (auxSlot < 0) throw GraphError("侧链插件或总线不存在", {w.to});
        }
        a.sends.push_back({index, &b, target, channels, point, auxSlot, {a.spec->rate, b.spec->rate}});
    }
    std::vector<Id> path;
    const auto visit = [&](auto&& self, Stage* s) -> void {
        if (s->mark == 2) return;
        if (s->mark == 1) {
            const auto start = std::find(path.begin(), path.end(), s->spec->id);
            std::vector<Id> loop(start, path.end());
            loop.push_back(s->spec->id);
            throw GraphError("检测到反馈环路", std::move(loop));
        }
        s->mark = 1;
        path.push_back(s->spec->id);
        for (const auto& edge : s->sends) self(self, edge.to);
        path.pop_back();
        s->mark = 2;
        order.push_back(s);
    };
    for (auto& s : stages) visit(visit, s.get());
    std::reverse(order.begin(), order.end());
    // First compute the longest path to every summing junction, including
    // the input to each sidechained insert. Times stay fractional until the
    // receiving rate is known. A dry tap before an insert is left untouched.
    std::unordered_map<Id, double> destinationDelay;
    int budget = 4 * 1024 * 1024; // 32 MiB of stereo delay storage per render plan.
    const auto allocate = [&](DelayLine& line, int frames, int rate, const Id& id) {
        if (frames < 0 || frames > 2 * rate || frames > budget)
            throw GraphError("路径延迟超出补偿范围，请移除高延迟插件", {id});
        budget -= frames;
        line.prepare(frames);
    };
    const auto framesAt = [](double ms, int rate) {
        return int(std::lround(std::max(0., ms) * rate / 1000.));
    };
    for (auto* s : order) {
        const auto& n = *s->spec;
        if (n.kind == Kind::destination)
            destinationDelay[n.device] = std::max(destinationDelay[n.device], s->arrival);
        std::vector<double> points{s->arrival};
        for (int i = 0; i < int(s->rack.size()); ++i) {
            auto& fx = s->rack[i];
            const int samples = fx->effect ? fx->effect->latency() : 0;
            const double meet = fx->effect ? std::max(points.back(), s->auxDelay[i]) : points.back();
            allocate(fx->alignMain, framesAt(meet - points.back(), n.rate), n.rate, n.id);
            allocate(fx->alignDry, samples, n.rate, n.id);
            const int delay = fx->alignMain.frames() + samples;
            if (delay > budget) throw GraphError("路径延迟超出补偿范围，请移除高延迟插件", {n.id});
            budget -= delay;
            fx->alignDirect.prepare(delay);
            s->insertDelay += delay;
            s->auxDelay[i] = meet;
            points.push_back(meet + 1000. * samples / n.rate);
        }
        s->delay = points.back();
        for (auto& w : s->sends) {
            const double src =
                s->spec->rate == w.to->spec->rate ? 0. : 1000. * Converter::delay / s->spec->rate;
            auto& arrival = w.auxSlot < 0 ? w.to->arrival : w.to->auxDelay[w.auxSlot];
            w.arrival = (w.point < 0 ? s->delay : points[w.point]) + src;
            arrival = std::max(arrival, w.arrival);
        }
    }
    // All canvas references to a destination also meet in the same buffer.
    for (auto* s : order)
        if (s->spec->kind == Kind::destination) s->arrival = s->delay = destinationDelay.at(s->spec->device);
    for (auto* s : order)
        for (auto& w : s->sends) {
            const int rate = w.to->spec->rate;
            const double at = w.auxSlot < 0 ? w.to->arrival : w.to->auxDelay[w.auxSlot];
            const int extra = framesAt(at - w.arrival, rate);
            allocate(w.compensation, extra, rate, w.to->spec->id);
            wireDelays.emplace(graph.wires[w.index].id, extra);
        }
    selectLoudness(graph.loudnessSource, true);
    setSends(graph, true);
}

void Plan::selectLoudness(const Id& id, bool reset) {
    Stage* stage = nullptr;
    if (!id.empty()) {
        const auto it = nodeById.find(id);
        if (it == nodeById.end() || it->second->spec->kind == Kind::source)
            throw GraphError("响度监视来源无效", {id});
        stage = it->second;
    }
    if (selected.stage == stage && !reset) return;
    selected.stage = stage;
    resetLoudness();
}

void Plan::resetLoudness() noexcept {
    ++selected.generation;
    targets.writable() = selected;
    targets.publish();
}

const LoudnessFrame* Plan::loudness() noexcept {
    const auto& frame = monitor.read();
    return selected.stage && frame.generation == selected.generation ? &frame : nullptr;
}

void Plan::measureLoudness() noexcept {
    const auto& target = targets.read();
    const auto* stage = target.stage;
    if (!stage) return;
    const auto* port = stage->port.get();
    const auto connection = port ? port->connection.load() : 0;
    const bool ready = !port || (stage->attached && stage->connection.load() == connection && port->ready);
    if (measuring != target.generation || ready != available || monitoredConnection != connection) {
        measuring = target.generation;
        available = ready;
        monitoredConnection = connection;
        monitor.reset(stage->spec->rate, measuring, ready);
    }
    // Post sends never mutate main. Output references have already summed,
    // faded and passed the panic gate in Endpoint::finish. Count that sum once.
    if (ready) monitor.process(port ? port->data : stage->main, stage->frames);
}

Parameters& Plan::params(const Id& node) const {
    return nodeById.at(node)->controls;
}
Processor& Plan::plugin(const Id& id) const {
    return *slotById.at(id);
}
double Plan::latency(const Id& node) const {
    return nodeById.at(node)->delay;
}
int Plan::wireDelay(const Id& wire) const {
    return wireDelays.at(wire);
}

bool Plan::structurallyEqual(const Graph& other) const {
    if (graph.nodes.size() != other.nodes.size() || graph.wires.size() != other.wires.size()) return false;
    for (size_t i = 0; i < graph.nodes.size(); ++i) {
        const auto& a = graph.nodes[i];
        const auto& b = other.nodes[i];
        if (a.id != b.id || a.kind != b.kind || a.rate != b.rate || a.channels != b.channels ||
            a.device != b.device || a.slots.size() != b.slots.size())
            return false;
        for (size_t j = 0; j < a.slots.size(); ++j) {
            const auto& x = a.slots[j];
            const auto& y = b.slots[j];
            if (x.id != y.id || x.type != y.type || x.vst2 != y.vst2 || x.buses != y.buses) return false;
        }
    }
    for (size_t i = 0; i < graph.wires.size(); ++i) {
        const auto& a = graph.wires[i];
        const auto& b = other.wires[i];
        if (a.id != b.id || a.from != b.from || a.to != b.to || a.tap != b.tap || a.plugin != b.plugin ||
            a.bus != b.bus)
            return false;
    }
    return true;
}

void Plan::setSends(const Graph& next, bool recall) {
    // Main inputs of a solo bus must stay open. A sidechain can still key
    // another mixer, but it never makes that mix part of the solo output.
    bool solo = false;
    for (size_t i = 0; i < stages.size(); ++i) {
        stages[i]->feedsSolo = stages[i]->fromSolo = next.nodes[i].solo;
        solo |= next.nodes[i].solo;
    }
    if (solo) {
        for (auto* s : order)
            if (s->fromSolo)
                for (const auto& w : s->sends)
                    if (w.auxSlot < 0) w.to->fromSolo = true;
        for (auto it = order.rbegin(); it != order.rend(); ++it)
            for (const auto& w : (*it)->sends)
                if (w.auxSlot < 0 && w.to->feedsSolo) (*it)->feedsSolo = true;
    }

    // Gate only where other signals would enter the solo mix or an output.
    // Keep upstream processing, meters and sidechain feeds running normally.
    auto& levels = sendLevels.writable();
    for (auto* s : order)
        for (auto& w : s->sends) {
            const bool excluded = solo && w.auxSlot < 0 && !s->fromSolo && !w.to->feedsSolo &&
                                  (w.to->fromSolo || w.to->spec->kind == Kind::destination);
            const float level = excluded ? 0.f : next.wires[w.index].sendLevel;
            levels[w.index] = level;
            if (recall) w.level = Ramp(level);
        }
    sendLevels.publish();
}

void Plan::setControls(const Graph& next, bool recall) {
    if (!structurallyEqual(next)) throw GraphError("拓扑已改变");
    for (const auto& n : next.nodes) validateControl(n);
    for (const auto& w : next.wires) validateLevel(w);
    selectLoudness(next.loudnessSource, recall);
    setSends(next, recall);
    for (const auto& n : next.nodes) {
        auto& stage = *nodeById.at(n.id);
        stage.controls.set(n);
        if (recall) {
            stage.resume();
            stage.fader = Ramp(gain(n.db));
            stage.audible = Ramp(n.mute ? 0.f : 1.f);
            stage.processing = Ramp(n.bypass ? 0.f : 1.f);
            stage.stereo = StereoControl(stage.matrix());
            auto& meter = stage.controls.meter;
            for (int c = 0; c < 2; ++c) meter.peak[c] = meter.rms[c] = meter.inputPeak[c] = 0.f;
            meter.reduction = 0.f;
            meter.clip = false;
        }
        for (const auto& slot : n.slots) {
            auto& fx = plugin(slot.id);
            fx.bypass = slot.bypass;
            if (recall) fx.wet = Ramp(slot.bypass ? 0.f : 1.f);
            if (fx.effect) {
                if (recall)
                    fx.effect->recall(slot.params);
                else
                    fx.effect->setParams(slot.params);
            }
        }
    }
}

void Plan::attachPorts() noexcept {
    for (auto* s : order)
        if (s->port) s->connection = s->port->connection.load();
}

void Plan::render(std::uint64_t tick, int count, int progress, bool leaving, bool panic) noexcept {
    const auto& levels = sendLevels.read();
    const bool resume = nextTick != UINT64_MAX && nextTick != tick;
    nextTick = tick + count;
    for (auto* s : order) {
        if (resume) s->resume();
        const auto& n = *s->spec;
        const int frames = int(frameAt(tick + count, n.rate) - frameAt(tick, n.rate));
        s->frames = frames;
        s->main.clear(frames);
        if (s->port) {
            s->attached = s->connection.load() == s->port->connection.load();
            if (s->attached) s->port->begin(n.kind, count, tick);
        }
        for (auto& fx : s->rack)
            for (auto& aux : fx->aux) aux.buffer.clear(frames);
    }
    for (auto* s : order) {
        const auto& n = *s->spec;
        const auto frames = s->frames;
        auto& b = s->main;
        if (n.kind == Kind::source && s->attached) {
            const auto& data = s->port->data;
            if (n.device.starts_with("capture:") || n.device.starts_with("asio:in:"))
                s->controls.meter.measureInput(data, frames);
            for (int c = 0; c < 2; ++c) std::copy_n(data[c].data(), frames, b[c].data());
        }
        float gr = 0;
        if (n.kind == Kind::mixer) {
            s->beginMixer();
            s->send(0, tick, levels);
            for (int j = 0; j < int(s->rack.size()); ++j) {
                auto& fx = *s->rack[j];
                fx.alignDirect.apply(s->direct, frames);
                if (s->running) gr = std::min(gr, fx.run(b, frames, n.rate, n.channels));
                s->send(j + 1, tick, levels);
            }
        }
        if (s->running) s->stereo.apply(b, frames, s->matrix(), n.rate / 100);
        if (n.kind == Kind::mixer) s->send(preFader, tick, levels);
        s->finishFader();
        if (n.kind == Kind::destination) {
            if (!s->attached) continue;
            if (panic || !s->port->ready) b.clear(frames);
            for (int i = 0; i < frames; ++i) {
                const float t = std::min(1.f, (progress + i + 1) / float(fadeFrames));
                const float f = leaving ? 1.f - t : t;
                for (int c = 0; c < 2; ++c) s->port->data[c][i] += b[c][i] * f;
            }
        } else {
            s->controls.meter.measure(b, frames, gr * s->processing.value);
            s->send(postFader, tick, levels);
        }
    }
}

void Plan::commit(std::uint64_t clock, int frames, bool panic, bool smooth) noexcept {
    for (auto* s : order)
        if (s->spec->kind == Kind::destination && s->attached &&
            s->connection.load() == s->port->connection.load()) {
            s->port->finish(frames, clock, panic, smooth);
            s->controls.meter.measure(s->port->data, frames);
        }
}

void Plan::drain(std::uint64_t clock, int frames, bool panic) noexcept {
    for (auto* s : order) {
        if (!s->port || s->connection.load() != s->port->connection.load()) continue;
        s->port->begin(s->spec->kind, frames, clock);
        if (s->spec->kind == Kind::destination) s->port->finish(frames, clock, panic, true);
    }
}

Engine::Edit::Edit(Engine& owner) : engine(owner) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while (engine.processing.test_and_set(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= deadline) throw GraphError("插件仍在处理音频，请稍后重试");
        std::this_thread::yield();
    }
}
Engine::Edit::~Edit() {
    engine.processing.clear(std::memory_order_release);
    // Destruction of retired processors must not lengthen the handoff.
    engine.collect();
}
void Engine::Edit::replace(std::shared_ptr<Plan> next) {
    if (auto* unused = engine.pending.exchange(new Publication{std::move(next)})) engine.retire(unused);
    engine.replace = true;
}

Engine::~Engine() {
    delete pending.exchange(nullptr);
    delete current;
    delete old;
    collect();
}
Plan* Engine::publish(std::shared_ptr<Plan> next) {
    auto* ptr = next.get();
    delete pending.exchange(new Publication{std::move(next)});
    collect();
    return ptr;
}
void Engine::retire(Publication* item) noexcept {
    auto* head = retired.load();
    do {
        item->retiredNext = head;
    } while (!retired.compare_exchange_weak(head, item));
}
void Engine::collect() {
    auto* p = retired.exchange(nullptr);
    while (p) {
        auto* next = p->retiredNext;
        delete p;
        p = next;
    }
}

void Engine::process(int count) noexcept {
    if (count <= 0 || count > maxBlock) return;
    const auto tick = rendered.load(std::memory_order_relaxed);
    const bool silent = panic.load();
    if (processing.test_and_set(std::memory_order_acquire)) {
        if (current) current->plan->drain(tick, count, silent);
        interrupted = true;
        rendered.store(tick + count, std::memory_order_release);
        return;
    }
    const bool smooth = interrupted || replace;
    interrupted = false;
    if (replace) {
        if (old) retire(old);
        if (current) retire(current);
        old = nullptr;
        current = pending.exchange(nullptr);
        progress = fadeFrames;
        replace = false;
    } else if (!old) {
        if (auto* next = pending.exchange(nullptr)) {
            // A -> B -> A within one block coalesces to A. Never process
            // the same stateful plug-in twice for a single block.
            if (current && current->plan == next->plan) {
                retire(next);
            } else {
                old = current;
                current = next;
                progress = 0;
            }
        }
    }
    if (old) old->plan->render(tick, count, progress, true, silent);
    if (current) current->plan->render(tick, count, progress, false, silent);
    if (current) current->plan->commit(tick, count, silent, smooth);
    if (current) current->plan->measureLoudness();
    if (old) old->plan->commit(tick, count, silent);
    progress = std::min(fadeFrames, progress + count);
    if (old && progress == fadeFrames) {
        retire(old);
        old = nullptr;
    }
    rendered.store(tick + count, std::memory_order_release);
    processing.clear(std::memory_order_release);
}
} // namespace kotoa
