#pragma once

#include "domain/clock.h"
#include "domain/fleet.h"

#include <cstdint>
#include <string>
#include <vector>

// The fleet's view of a plan, for a machine connected to a hub: what the hub
// says now, or, when it can't be reached, what it said last (marked stale).
class FleetViewService {
  public:
    FleetViewService(FleetSource &source, FleetCache &cache, const Clock &clock)
        : m_source(source), m_cache(cache), m_clock(clock) {}

    struct View {
        bool ok = false;             // there is a payload
        bool stale = false;          // it is the last one read, not the hub's answer now
        std::int64_t fetchedAt = 0;  // when it was read, ms since epoch
        std::string payload;         // the hub's JSON
        std::string error;           // why there is no answer now (also when stale)
    };
    // The status of one account of a provider's plan.
    [[nodiscard]] View status(const std::string &provider, const std::string &account);

    struct Accounts {
        bool ok = false;
        bool stale = false;
        std::int64_t fetchedAt = 0;
        std::vector<std::string> accounts;  // the provider's, in the hub's order
        std::string error;
    };
    // The accounts of a provider the fleet has pools for.
    [[nodiscard]] Accounts accounts(const std::string &provider);

    // The account to show when none is named: `local` (this machine's) when
    // the fleet has it, else the first; empty when there are none.
    [[nodiscard]] static std::string pick(const std::vector<std::string> &accounts, const std::string &local);

  private:
    FleetSource &m_source;
    FleetCache &m_cache;
    const Clock &m_clock;
};
