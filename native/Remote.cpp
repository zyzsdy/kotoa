// SPDX-License-Identifier: AGPL-3.0-only
#include "Remote.h"
#include <boost/asio.hpp>
#include <boost/beast/websocket.hpp>
#include <juce_core/juce_core.h>
#include <bit>
#include <deque>
#include <thread>
#include <set>
#include <mutex>

namespace kotoa {
namespace {
namespace asio = boost::asio;
namespace ws = boost::beast::websocket;
using asio::ip::tcp;
using asio::ip::udp;
using Error = boost::system::error_code;
using namespace std::chrono_literals;

struct OscReader {
    std::string_view data;
    std::uint32_t word() {
        if (data.size() < 4) throw false;
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) value = (value << 8) | static_cast<unsigned char>(data[i]);
        data.remove_prefix(4);
        return value;
    }
    std::string_view text() {
        auto n = data.find('\0');
        if (n == data.npos || n > 256) throw false;
        auto end = (n + 4) & ~std::size_t(3);
        if (end > data.size()) throw false;
        for (auto i = n; i < end; ++i)
            if (data[i]) throw false;
        auto result = data.substr(0, n);
        data.remove_prefix(end);
        return result;
    }
    void parse(std::vector<RemoteEvent>& events, int depth = 0) {
        if (depth > 4 || events.size() >= 64 || data.size() % 4) throw false;
        auto address = text();
        if (address == "#bundle") {
            if (word() != 0 || word() != 1) throw false; // immediate bundles only
            while (!data.empty()) {
                auto length = word();
                if (length > data.size()) throw false;
                OscReader{data.substr(0, length)}.parse(events, depth + 1);
                data.remove_prefix(length);
            }
            return;
        }
        if (!address.starts_with('/') || address.size() < 2 ||
            std::ranges::any_of(address, [](unsigned char c) { return c < 33 || c > 126; }))
            throw false;
        auto tags = text();
        if (!tags.starts_with(',') || tags.size() > 17) throw false;
        if (tags == ",") events.push_back({"osc", std::string(address), "fire", 1});
        for (size_t i = 1; i < tags.size(); ++i) {
            double value;
            switch (tags[i]) {
            case 'f':
                value = std::bit_cast<float>(word());
                break;
            case 'i':
                value = std::bit_cast<std::int32_t>(word());
                break;
            case 'T':
                value = 1;
                break;
            case 'F':
                value = 0;
                break;
            default:
                throw false;
            }
            if (!std::isfinite(value) || events.size() >= 64) throw false;
            auto name = std::string(address);
            if (i > 1) name += "#" + std::to_string(i);
            events.push_back({"osc", name, "value", value});
        }
        if (!data.empty()) throw false;
    }
};
} // namespace

struct Remote::Server {
    struct Peer;
    RemoteConfig config;
    asio::io_context io;
    tcp::acceptor listener{io};
    udp::socket osc{io};
    udp::endpoint sender;
    asio::ip::address allowed;
    std::array<char, 8193> buffer{};
    int wsPort = 0, oscPort = 0, serial = 0;
    std::atomic<int> clients{}, dropped{};
    std::mutex lock;
    std::vector<RemoteEvent> events;
    std::set<std::shared_ptr<Peer>> peers;
    std::string snapshot, pending;
    std::jthread worker;

    explicit Server(const RemoteConfig& settings) : config(settings) {
        Error ec;
        const auto local = asio::ip::address_v4::loopback();
        const auto any = asio::ip::address_v4::any();
        if (config.ws) {
            if (config.token.size() < 24 || config.ws < 1024 || config.ws > 65535) {
                wsPort = -WSAEINVAL;
            } else {
                listener.open(tcp::v4(), ec);
                if (!ec) listener.bind({config.wsLan ? any : local, (unsigned short)config.ws}, ec);
                if (!ec) listener.listen(8, ec);
                wsPort = ec ? -ec.value() : config.ws;
                if (!ec) accept();
            }
        }
        if (config.osc) {
            allowed = asio::ip::make_address_v4(config.oscPeer, ec);
            if (ec || allowed.is_unspecified() || allowed.is_multicast() || config.osc < 1024 ||
                config.osc > 65535) {
                oscPort = -WSAEINVAL;
            } else {
                osc.open(udp::v4(), ec);
                if (!ec) osc.bind({allowed.is_loopback() ? local : any, (unsigned short)config.osc}, ec);
                oscPort = ec ? -ec.value() : config.osc;
                if (!ec) receive();
            }
        }
        worker = std::jthread([this] { io.run(); });
    }
    ~Server() {
        io.stop();
        if (worker.joinable()) worker.join();
    }
    void enqueue(RemoteEvent event) {
        event.time = GetTickCount64();
        std::lock_guard guard(lock);
        if (events.size() >= 512) {
            events.clear();
            // Never let dropped releases leave a remote microphone open.
            events.push_back({"remote", "", "cancel"});
            ++dropped;
            return;
        }
        events.push_back(std::move(event));
    }
    void receive() {
        osc.async_receive_from(asio::buffer(buffer), sender, [this](Error ec, size_t n) {
            if (!ec && sender.address() == allowed && n < buffer.size()) {
                std::vector<RemoteEvent> list;
                try {
                    OscReader{{buffer.data(), n}}.parse(list);
                    for (auto& event : list) enqueue(std::move(event));
                } catch (bool) {
                    ++dropped;
                }
            } else if (ec || n == buffer.size())
                ++dropped;
            receive();
        });
    }
    struct Peer : std::enable_shared_from_this<Peer> {
        Server& owner;
        std::string source;
        ws::stream<tcp::socket> socket;
        boost::beast::flat_buffer data{4096};
        asio::steady_timer deadline;
        std::deque<std::string> output;
        bool live = false, ended = false;
        Peer(Server& server, tcp::socket incoming)
            : owner(server), source("ws:" + std::to_string(++server.serial)), socket(std::move(incoming)),
              deadline(server.io) {}
        void start() {
            deadline.expires_after(5s);
            deadline.async_wait([self = shared_from_this()](Error ec) {
                if (!ec) self->end();
            });
            socket.read_message_max(4096);
            socket.set_option(ws::stream_base::timeout{5s, 30s, true});
            socket.async_accept([self = shared_from_this()](Error ec) {
                if (ec)
                    self->end();
                else
                    self->read();
            });
        }
        void end() {
            if (ended) return;
            ended = true;
            if (live) {
                --owner.clients;
                owner.enqueue({source, "", "cancel"});
            }
            Error ignored;
            socket.next_layer().close(ignored);
            deadline.cancel();
            owner.peers.erase(shared_from_this());
        }
        void read() {
            if (ended) return;
            socket.async_read(data, [self = shared_from_this()](Error ec, size_t) {
                if (ec || !self->socket.got_text() || self->ended) return self->end();
                auto bytes = self->data.data();
                auto message = std::string_view(static_cast<const char*>(bytes.data()), bytes.size());
                // The protocol only permits small, flat messages. Bound parser nesting even before auth.
                if (std::ranges::count(message, '{') + std::ranges::count(message, '[') > 16 ||
                    message.find('\0') != message.npos)
                    return self->end();
                auto obj = juce::JSON::parse(juce::String::fromUTF8(message.data(), int(message.size())));
                self->data.consume(bytes.size());
                self->handle(obj);
                self->read();
            });
        }
        void handle(const juce::var& obj) {
            auto type = obj["type"].toString().toStdString();
            if (!live) {
                if (type != "auth" || !obj["token"].isString() ||
                    obj["token"].toString().toStdString() != owner.config.token)
                    return end();
                deadline.cancel();
                live = true;
                ++owner.clients;
                send(R"({"type":"ready","version":1})");
                send(owner.snapshot);
                return;
            }
            if (type == "list") return send(owner.snapshot);
            const auto& v = obj["value"];
            const bool numeric = v.isDouble() || v.isInt() || v.isInt64();
            if ((type != "down" && type != "up" && type != "fire" && type != "value" && type != "delta" &&
                 type != "cancel") ||
                !obj["id"].isString() || obj["id"].toString().isEmpty() ||
                obj["id"].toString().length() > 256 ||
                ((type == "value" || type == "delta") && (!numeric || !std::isfinite(double(v))))) {
                return send(R"({"type":"error","code":"invalid"})");
            }
            owner.enqueue({source, obj["id"].toString().toStdString(), type, numeric ? double(v) : 1.});
        }
        void send(const std::string& msg) {
            if (ended || msg.empty()) return;
            if (output.size() >= 8) return end();
            output.push_back(msg);
            if (output.size() == 1) write();
        }
        void write() {
            socket.text(true);
            socket.async_write(asio::buffer(output.front()), [self = shared_from_this()](Error ec, size_t) {
                if (ec || self->ended) return self->end();
                self->output.pop_front();
                if (!self->output.empty()) self->write();
            });
        }
    };
    void accept() {
        listener.async_accept([this](Error ec, tcp::socket socket) {
            if (!ec && peers.size() < 12) {
                auto peer = std::make_shared<Peer>(*this, std::move(socket));
                peers.insert(peer);
                peer->start();
            }
            accept();
        });
    }
};

Remote::Remote() = default;
Remote::~Remote() = default;
void Remote::configure(const RemoteConfig& config) {
    if (server && config == server->config && server->wsPort >= 0 && server->oscPort >= 0) return;
    server.reset();
    if (config.ws || config.osc) server = std::make_unique<Server>(config);
}
RemoteStatus Remote::status() const {
    if (!server) return {};
    return {server->wsPort, server->oscPort, server->clients.load(), server->dropped.load()};
}
std::vector<RemoteEvent> Remote::drain() {
    std::vector<RemoteEvent> result;
    if (server) {
        std::lock_guard guard(server->lock);
        result.swap(server->events);
    }
    return result;
}
void Remote::publish(const std::string& snapshot) {
    if (!server || server->wsPort <= 0) return;
    std::lock_guard guard(server->lock);
    bool queued = !server->pending.empty();
    server->pending = snapshot;
    if (!queued)
        asio::post(server->io, [s = server.get()] {
            {
                std::lock_guard guard(s->lock);
                s->snapshot = std::exchange(s->pending, {});
            }
            for (auto& peer : std::vector(s->peers.begin(), s->peers.end()))
                if (peer->live) peer->send(s->snapshot);
        });
}
void Remote::reject(const std::string& source, const std::string& code) {
    if (server && source.starts_with("ws:"))
        asio::post(server->io, [s = server.get(), source, code] {
            for (auto& peer : s->peers)
                if (peer->source == source || source.starts_with(peer->source + ":")) {
                    auto target = peer;
                    target->send(R"({"type":"error","code":")" + code + "\"}");
                    break;
                }
        });
}
} // namespace kotoa
