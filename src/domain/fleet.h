#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The fleet as this machine reads it from the hub it is connected to: the
// pools (one account of one provider's plan each) and the status of one. The
// payloads are the hub's own JSON, passed through as text; the core decides
// only when to fall back on what was read before.

// One pool, as much of it as choosing an account needs.
struct FleetPoolRef {
    std::string id;
    std::string provider;
    std::string account;
};

// What the hub answered.
struct FleetFetch {
    enum class Kind : std::uint8_t {
        Ok,           // the hub answered with the payload
        Unreachable,  // no answer, or one the hub couldn't give (a 5xx): what was read before stands in
        Refused,      // the hub answered no (a 4xx): asking again won't change it
    };
    Kind kind = Kind::Unreachable;
    std::string payload;              // the JSON the hub sent, when Ok
    std::vector<FleetPoolRef> pools;  // read from the payload of /v1/pools
    std::string error;                // why, when not Ok
};

// Reads the hub, waiting a short, bounded time.
class FleetSource {
  public:
    FleetSource() = default;
    FleetSource(const FleetSource &) = delete;
    FleetSource &operator=(const FleetSource &) = delete;
    FleetSource(FleetSource &&) = delete;
    FleetSource &operator=(FleetSource &&) = delete;
    virtual ~FleetSource() = default;
    // GET /v1/pools, with the pools it lists.
    [[nodiscard]] virtual FleetFetch pools() = 0;
    // GET /v1/status?provider=P&account=A.
    [[nodiscard]] virtual FleetFetch status(const std::string &provider, const std::string &account) = 0;
};

// A payload as last read, and when.
struct FleetCached {
    std::string payload;
    std::vector<FleetPoolRef> pools;  // of a pools payload
    std::int64_t fetchedAt = 0;       // ms since epoch
};

// The last answers the hub gave, kept for when it can't be reached.
class FleetCache {
  public:
    FleetCache() = default;
    FleetCache(const FleetCache &) = delete;
    FleetCache &operator=(const FleetCache &) = delete;
    FleetCache(FleetCache &&) = delete;
    FleetCache &operator=(FleetCache &&) = delete;
    virtual ~FleetCache() = default;
    [[nodiscard]] virtual std::optional<FleetCached> loadPools() const = 0;
    [[nodiscard]] virtual bool savePools(const FleetCached &pools) = 0;
    [[nodiscard]] virtual std::optional<FleetCached> loadStatus(const std::string &provider,
                                                                const std::string &account) const = 0;
    [[nodiscard]] virtual bool saveStatus(const std::string &provider, const std::string &account,
                                          const FleetCached &status) = 0;
};
