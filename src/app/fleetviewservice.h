#pragma once

#include "domain/clock.h"
#include "domain/fleet.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Where a read of the fleet may come from.
enum class FleetReadPolicy : std::uint8_t {
    PreferFresh,  // the answer kept while it is fresh, else the hub
    ForceLive,    // always the hub
    CacheOnly,    // the answer kept, however old, without asking the hub
};

// The fleet's view of a plan, for a machine connected to a hub: what the hub
// says now (or said a moment ago), or, when it can't be reached, what it said
// last (marked stale).
class FleetViewService {
  public:
    // How long an answer stands for the hub's own, in ms: longer than the
    // daemon's 30 seconds between reads, so what it keeps never runs out.
    static constexpr std::int64_t DefaultFreshMs = 45'000;

    FleetViewService(FleetSource &source, FleetCache &cache, const Clock &clock, std::int64_t freshMs = DefaultFreshMs)
        : m_source(source), m_cache(cache), m_clock(clock), m_freshMs(freshMs) {}

    struct View {
        bool ok = false;             // there is a payload
        bool stale = false;          // it is an older answer, no longer fresh
        std::int64_t fetchedAt = 0;  // when it was read, ms since epoch
        std::string payload;         // the hub's JSON
        std::string error;           // why the hub gave no answer now (also when stale); empty when it wasn't asked
    };
    // The status of one account of a provider's plan.
    [[nodiscard]] View status(const std::string &provider, const std::string &account,
                              FleetReadPolicy policy = FleetReadPolicy::PreferFresh);

    struct Accounts {
        bool ok = false;
        bool stale = false;
        std::int64_t fetchedAt = 0;
        std::vector<std::string> accounts;  // the provider's, in the hub's order
        std::string error;
    };
    // The accounts of a provider the fleet has pools for.
    [[nodiscard]] Accounts accounts(const std::string &provider, FleetReadPolicy policy = FleetReadPolicy::PreferFresh);

    struct Warmed {
        std::size_t accounts = 0;  // the accounts the hub has pools for
        std::size_t failed = 0;    // those whose status couldn't be read now
        std::string error;         // why not everything was read; empty when it was
    };
    // Reads the pools and the status of every account in them from the hub, so
    // the next reads find them kept. An account that fails doesn't stop the rest.
    [[nodiscard]] Warmed warm();

    // The account to show when none is named: `local` (this machine's) when
    // the fleet has it, else the first; empty when there are none.
    [[nodiscard]] static std::string pick(const std::vector<std::string> &accounts, const std::string &local);

  private:
    // Whether an answer still stands for the hub's own. One from the future (the
    // clock was set back) doesn't, or it would stand until the clock caught up.
    [[nodiscard]] bool isFresh(const FleetCached &kept) const;

    FleetSource &m_source;
    FleetCache &m_cache;
    const Clock &m_clock;
    std::int64_t m_freshMs;
};
