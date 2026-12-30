// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace kotoa {
struct RemoteConfig {
    int ws = 0, osc = 0;
    bool wsLan = false;
    std::string oscPeer, token;
    bool operator==(const RemoteConfig&) const = default;
};

struct RemoteEvent {
    // No raw WebSocket commands cross the network thread boundary.
    std::string source, target, kind;
    double value = 0;
    std::uint64_t time = 0;
};

struct RemoteStatus {
    int ws = 0, osc = 0; // zero when disabled, bound port or negative system error
    int clients = 0, dropped = 0;
    bool operator==(const RemoteStatus&) const = default;
};

class Remote {
  public:
    Remote();
    ~Remote();
    void configure(const RemoteConfig& config);
    RemoteStatus status() const;
    std::vector<RemoteEvent> drain();
    void publish(const std::string& snapshot);
    void reject(const std::string& source, const std::string& code);

  private:
    struct Server;
    std::unique_ptr<Server> server;
};
} // namespace kotoa
