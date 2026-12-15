#pragma once

#include "domain/reading.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// A pool is one account of one provider's plan, wherever its agents run: the
// laptop and every machine that pushes to the hub add up in it. Its id is the
// provider's and the account's ("<provider>-<account>"), the name a dispatcher
// routes work by.

// One limit window of a pool, as its latest reading has it.
struct PoolWindow {
    std::string window;
    double percent = 0;         // used, 0-100; 0 once the window has reset
    std::int64_t resetsAt = 0;  // ms since epoch; 0: not known
    std::int64_t at = 0;        // when it was read, ms since epoch
};

struct Pool {
    std::string id;
    std::string provider;
    std::string account;
    std::vector<PoolWindow> windows;  // by window id
    std::string tightest;             // the window with the least left
    double headroom = 0;              // percent left on the tightest window
    std::int64_t updatedAt = 0;       // its newest reading
    bool fresh = false;               // read recently enough to route by
};

// The name an account has in the fleet: its alias, or its own when it has none.
[[nodiscard]] std::string fleetAccount(const std::map<std::string, std::string> &aliases, const std::string &account);

// The pools the readings show: each account's latest reading of each window.
// Readings that don't name their account belong to no pool. `aliases` renames
// accounts (one machine's "main" is the fleet's "personal"). A window whose
// reset has passed counts as unused. A pool is fresh when its newest reading
// is at most `freshFor` ms old. In order of id.
[[nodiscard]] std::vector<Pool> poolsOf(const std::vector<Reading> &readings,
                                        const std::map<std::string, std::string> &aliases, std::int64_t now,
                                        std::int64_t freshFor);

// The pool to send new work to: the fresh one with the most headroom (the
// first by id when two tie). Empty when none is fresh.
[[nodiscard]] std::string recommendedPool(const std::vector<Pool> &pools);
