#pragma once

#include "domain/reading.h"
#include "domain/window.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A pool is one account of one provider's plan, wherever its agents run: the
// laptop and every machine that pushes to the hub add up in it. Its id is the
// provider's and the account's ("<provider>-<account>"), the name a dispatcher
// routes work by.

// How a window's use compares with the time gone in it: the share of the
// window that has passed is the pace a plan used evenly would be at.
enum class PaceStatus : std::uint8_t {
    Idle,      // no window running, or no length to pace it by
    Under,     // more than 5 points behind the pace
    On,        // within 5 points of it
    Over,      // more than 5 points ahead
    Critical,  // more than 15 points ahead, or used up
};

// "idle", "under", "on", "over", "critical".
[[nodiscard]] std::string_view paceStatusName(PaceStatus status);

// The pace of a window `delta` points ahead of (behind, when negative) the
// time gone in it, with `percent` used.
[[nodiscard]] PaceStatus paceStatusOf(double percent, double delta);

// One limit window of a pool, as its latest reading has it, and how its
// provider declares it.
struct PoolWindow {
    std::string window;
    double percent = 0;                         // used, 0-100; 0 once the window has reset
    std::int64_t resetsAt = 0;                  // ms since epoch; 0: not known
    std::int64_t at = 0;                        // when it was read, ms since epoch
    std::string label;                          // the provider's name for it; the id when it isn't declared
    std::string shortLabel;                     // the same, for narrow places
    bool primary = false;                       // the provider's main window
    double remaining = 100.0;                   // left, 0-100
    std::optional<std::int64_t> lengthSeconds;  // how long it lasts, when declared
    bool active = false;                        // it hasn't reset yet
    std::optional<std::int64_t> startedAt;      // ms since epoch, when active and its length is known
    std::optional<double> pacePercent;          // the share of it gone, 0-100, when it started
    std::optional<double> paceDelta;            // percent - pacePercent
    PaceStatus paceStatus = PaceStatus::Idle;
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
// is at most `freshFor` ms old. Each window is labelled and paced by how
// `providers` declare it; one none declares is named by its id and idle. In
// order of id.
[[nodiscard]] std::vector<Pool> poolsOf(const std::vector<Reading> &readings,
                                        const std::map<std::string, std::string> &aliases, std::int64_t now,
                                        std::int64_t freshFor, const std::vector<ProviderInfo> &providers = {});

// The pool to send new work to: the fresh one with the most headroom (the
// first by id when two tie). Empty when none is fresh.
[[nodiscard]] std::string recommendedPool(const std::vector<Pool> &pools);
