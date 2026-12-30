// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "Common.h"
#include "RenderClock.h"

struct IASIO;
namespace kotoa {
class Port;

struct AsioDriver {
    Id id;
    Text name;
};
struct AsioEndpoint {
    Id id;
    Kind kind;
    Text name;
    int first{}, count{}, rate{};
};
struct AsioConfig {
    int frames{}; // 0 = driver preferred
    int rate{};   // 0 = follow the hardware clock
    bool enabled = true; // Scenes saved before the switch allowed ASIO.
    bool operator==(const AsioConfig&) const = default;
};
inline constexpr int asioRates[]{44100, 48000, 88200, 96000, 176400, 192000};
struct AsioAccess {
    std::function<std::vector<AsioDriver>()> enumerate;
    // A successful factory returns one owned reference, released on the STA.
    std::function<IASIO*(const Id&)> create;
};
bool validAsioId(const Id& id, Kind kind);
Id asioDriverId(const Id& id);

class AsioHost {
  public:
    AsioHost(RenderClock* clock, AsioAccess access);
    ~AsioHost();
    void refresh();
    void inspect(const Id& driver, bool panel);
    void sync(const std::vector<std::shared_ptr<Port>>& ports, AsioConfig config);
    void stop();
    void shutdown();
    bool poll();
    bool available(const Id& device) const;
    Id failedDriver() const;
    const std::vector<AsioEndpoint>& channels() const;
    Value status() const;
    unsigned errors() const;
    static std::vector<AsioDriver> enumerate();

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace kotoa
