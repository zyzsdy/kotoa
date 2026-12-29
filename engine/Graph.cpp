// SPDX-License-Identifier: AGPL-3.0-only
#include "Graph.h"
#include <set>
#include <tuple>

namespace kotoa {
namespace {
void validateControl(const Node& n) {
    if (!std::isfinite(n.db) || n.db < -60 || n.db > 12) throw GraphError("推子超出范围", {n.id});
}
void requireId(const Id& id) {
    if (id.empty() || id.size() > 256) throw GraphError("标识为空或过长");
}
} // namespace

void Endpoint::begin(Kind kind, int frames, std::uint64_t tick) noexcept {
    if (started == tick) return;
    started = tick;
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

void Endpoint::finish(int frames, std::uint64_t tick, bool panic) noexcept {
    if (committed == tick) return;
    committed = tick;
    const bool live = ready.load() && !panic;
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
            }
        }
    }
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
            block[c][i] = std::isfinite(x) ? dry[c][i] + mix * (x - dry[c][i]) : 0.f;
        }
        if (channels == 1) block[1][i] = block[0][i];
    }
    return effect->reduction() * wet.value;
}

struct Plan::Send {
    const Id* id;
    Stage* to;
    Block* target;
    int channels;
    int point;
    int auxSlot;
    Converter converter;
    double arrival = 0;
    DelayLine compensation;
};
struct Plan::Stage {
    const Node* spec;
    Parameters controls;
    Ramp fader;
    std::shared_ptr<Endpoint> port;
    Block main;
    std::vector<std::unique_ptr<Processor>> rack;
    std::vector<Send> sends;
    int frames = 0, mark = 0;
    double arrival = 0, delay = 0;
    std::vector<double> auxDelay;
    void send(int point, std::uint64_t tick) noexcept {
        for (auto& w : sends)
            if (w.point == point) {
                if (!w.compensation.frames()) {
                    w.converter.add(main, frames, *w.target, w.to->frames, w.channels, tick);
                } else {
                    Block converted;
                    w.converter.add(main, frames, converted, w.to->frames, w.channels, tick);
                    w.compensation.apply(converted, w.to->frames);
                    for (int c = 0; c < 2; ++c)
                        for (int i = 0; i < w.to->frames; ++i) (*w.target)[c][i] += converted[c][i];
                }
            }
    }
};

Plan::~Plan() = default;
Plan::Plan(Graph input, const Connect& connect, const Instantiate& instantiate) : graph(std::move(input)) {
    if (graph.nodes.size() > 256 || graph.wires.size() > 2048) throw GraphError("超出音频处理容量");
    std::unordered_map<Id, std::pair<Kind, std::shared_ptr<Endpoint>>> ports;
    for (auto& n : graph.nodes) {
        requireId(n.id);
        validateControl(n);
        if (nodeById.contains(n.id)) throw GraphError("重复节点", {n.id});
        if ((n.rate != 44100 && n.rate != clockRate) || (n.channels != 1 && n.channels != 2) ||
            (n.kind != Kind::mixer && (n.rate != clockRate || n.device.empty() || !n.slots.empty())) ||
            n.slots.size() > 64)
            throw GraphError("节点格式无效", {n.id});
        auto& s = *stages.emplace_back(std::make_unique<Stage>());
        nodeById.emplace(n.id, &s);
        s.spec = &n;
        s.controls.db = n.db;
        s.controls.mute = n.mute;
        s.fader = Ramp(n.mute ? 0 : gain(n.db));
        if (n.kind != Kind::mixer) {
            auto [it, added] = ports.try_emplace(n.device, n.kind, nullptr);
            if (added) it->second.second = connect(n.device, n.kind);
            if (it->second.first != n.kind || !it->second.second)
                throw GraphError("设备方向或绑定无效", {n.id});
            s.port = it->second.second;
        }
        for (auto& slot : n.slots) {
            requireId(slot.id);
            if (slotById.contains(slot.id)) throw GraphError("重复插件实例", {n.id});
            auto& fx = *s.rack.emplace_back(std::make_unique<Processor>());
            slotById.emplace(slot.id, &fx);
            fx.bypass = slot.bypass;
            fx.wet = Ramp(slot.bypass ? 0.f : 1.f);
            fx.effect = instantiate(slot, n.rate, n.channels);
            if (!fx.effect && slot.error.empty()) slot.error = "缺失插件";
            if (slot.buses.size() > 16) throw GraphError("辅助总线过多", {n.id});
            std::set<int> ids;
            for (const auto& b : slot.buses) {
                if (b.index < 1 || b.index > 64 || (b.channels != 1 && b.channels != 2) ||
                    !ids.insert(b.index).second)
                    throw GraphError("辅助总线无效", {n.id});
                fx.aux.push_back({b.index, b.channels});
            }
            s.auxDelay.push_back(0);
        }
    }

    std::set<Id> wireIds;
    std::set<std::tuple<Id, Id, Id, Id, int>> edges;
    for (const auto& w : graph.wires) {
        requireId(w.id);
        if (!wireIds.insert(w.id).second || !edges.emplace(w.from, w.to, w.tap, w.plugin, w.bus).second)
            throw GraphError("重复连线", {w.from, w.to});
        if (!nodeById.contains(w.from) || !nodeById.contains(w.to))
            throw GraphError("连线端点不存在", {w.from, w.to});
        auto& a = *nodeById.at(w.from);
        auto& b = *nodeById.at(w.to);
        if (a.spec->kind == Kind::destination || b.spec->kind == Kind::source ||
            (a.spec->kind != Kind::mixer && w.tap != "post"))
            throw GraphError("端口方向无效", {w.from, w.to});
        int point = -1;
        if (w.tap == "raw")
            point = 0;
        else if (w.tap == "pre")
            point = int(a.rack.size());
        else if (w.tap != "post") {
            for (int i = 0; i < int(a.rack.size()); ++i)
                if (w.tap == "after:" + a.spec->slots[i].id) point = i + 1;
            if (point < 0) throw GraphError("取点插件不存在", {w.from});
        }
        Block* target = &b.main;
        int channels = b.spec->channels, auxSlot = -1;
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
        a.sends.push_back({&w.id, &b, target, channels, point, auxSlot, {a.spec->rate, b.spec->rate}});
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
            wireDelays.emplace(*w.id, extra);
        }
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
            if (x.id != y.id || x.type != y.type || x.buses != y.buses) return false;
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

void Plan::setControls(const Graph& next) {
    if (!structurallyEqual(next)) throw GraphError("拓扑已改变");
    for (const auto& n : next.nodes) validateControl(n);
    for (const auto& n : next.nodes) {
        auto& p = params(n.id);
        p.db = n.db;
        p.mute = n.mute;
        for (const auto& slot : n.slots) plugin(slot.id).bypass = slot.bypass;
    }
}

void Plan::render(std::uint64_t tick, int count, int progress, bool leaving, bool panic) noexcept {
    for (auto* s : order) {
        const auto& n = *s->spec;
        const int frames = int(frameAt(tick + count, n.rate) - frameAt(tick, n.rate));
        s->frames = frames;
        s->main.clear(frames);
        if (s->port) s->port->begin(n.kind, count, tick);
        for (auto& fx : s->rack)
            for (auto& aux : fx->aux) aux.buffer.clear(frames);
    }
    for (auto* s : order) {
        const auto& n = *s->spec;
        const auto frames = s->frames;
        auto& b = s->main;
        if (n.kind == Kind::source) {
            const auto& data = s->port->data;
            for (int i = 0; i < frames; ++i) {
                b[0][i] = n.channels == 1 ? .5f * (data[0][i] + data[1][i]) : data[0][i];
                b[1][i] = n.channels == 1 ? b[0][i] : data[1][i];
            }
        }
        s->send(0, tick);
        float gr = 0;
        for (int j = 0; j < int(s->rack.size()); ++j) {
            gr = std::min(gr, s->rack[j]->run(b, frames, n.rate, n.channels));
            s->send(j + 1, tick);
        }
        s->fader.set(s->controls.mute ? 0.f : gain(s->controls.db), n.rate / 100);
        for (int i = 0; i < frames; ++i) {
            const float value = s->fader.next();
            b[0][i] *= value;
            b[1][i] *= value;
        }
        if (n.kind == Kind::destination) {
            if (panic || !s->port->ready) b.clear(frames);
            for (int i = 0; i < frames; ++i) {
                const float t = std::min(1.f, (progress + i + 1) / float(fadeFrames));
                const float f = leaving ? 1.f - t : t;
                for (int c = 0; c < 2; ++c) s->port->data[c][i] += b[c][i] * f;
            }
        } else {
            s->controls.meter.measure(b, frames, gr);
            s->send(-1, tick);
        }
    }
}

void Plan::commit(std::uint64_t clock, int frames, bool panic) noexcept {
    for (auto* s : order)
        if (s->spec->kind == Kind::destination) {
            s->port->finish(frames, clock, panic);
            s->controls.meter.measure(s->port->data, frames);
        }
}

Engine::~Engine() {
    delete pending.exchange(nullptr);
    delete current;
    delete old;
    collect();
}
Plan* Engine::publish(std::unique_ptr<Plan> next) {
    auto* ptr = next.release();
    delete pending.exchange(ptr);
    collect();
    return ptr;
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
    if (!old)
        if (auto* plan = pending.exchange(nullptr)) {
            old = current;
            current = plan;
            progress = 0;
        }
    const auto tick = rendered.load(std::memory_order_relaxed);
    const bool silent = panic.load();
    if (old) old->render(tick, count, progress, true, silent);
    if (current) current->render(tick, count, progress, false, silent);
    if (current) current->commit(tick, count, silent);
    if (old) old->commit(tick, count, silent);
    progress = std::min(fadeFrames, progress + count);
    if (old && progress == fadeFrames) {
        auto* head = retired.load();
        do {
            old->retiredNext = head;
        } while (!retired.compare_exchange_weak(head, old));
        old = nullptr;
    }
    rendered.store(tick + count, std::memory_order_release);
}
} // namespace kotoa
