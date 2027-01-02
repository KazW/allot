#pragma once

#include "domain/limit_event.h"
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
    // Only of a plan that reports no percentages: what was used in the rolling
    // window that ends now. Its percent, remaining and reset aren't known then.
    std::optional<std::int64_t> tokens;
    // Its percent and remaining are known after all, as a guess: the tokens
    // against a cap set for the account (TokenCap), not the provider's word.
    bool estimated = false;
    [[nodiscard]] bool percentKnown() const { return !tokens || estimated; }
};

struct Pool {
    std::string id;
    std::string provider;
    std::string account;
    std::vector<PoolWindow> windows;  // by window id
    std::string tightest;             // the window with the least left; of equals, an active one, then the primary
    double headroom = 0;              // percent left on the tightest window; 0 while limited; see headroomKnown
    std::int64_t updatedAt = 0;       // its newest reading, or response or limit when it isn't metered
    bool fresh = false;               // read recently enough to route by, or limited
    bool metered = true;              // false: the plan reports no percentages, only the limits it hits
    bool limited = false;             // it hit its limit, which has not ended
    std::int64_t limitedAt = 0;       // when, ms since epoch; 0 when not limited
    std::int64_t retryAt = 0;         // when the limit ends (see limitEnd), ms since epoch; 0 when not limited
    bool estimated = false;           // its headroom is a guess, from a cap on a window that isn't metered
    [[nodiscard]] bool headroomKnown() const { return metered || limited || estimated; }
};

// The rolling windows a plan without percentages is counted over.
namespace TokenWindows {
constexpr std::int64_t Short = 5LL * 60 * 60 * 1000;
constexpr std::int64_t Long = 7LL * 24 * 60 * 60 * 1000;
}

// What an account used lately, all kinds of tokens together.
struct TokenUse {
    std::string account;
    std::int64_t inShort = 0;  // in the last TokenWindows::Short
    std::int64_t inLong = 0;   // in the last TokenWindows::Long
    std::int64_t lastAt = 0;   // its latest response, ms since epoch; 0: none
};

// The tokens an account is taken to have in each rolling window, set by hand
// from its past limits. 0: no cap, so nothing is estimated for that window.
struct TokenCap {
    std::int64_t inShort = 0;
    std::int64_t inLong = 0;
};

// What an account had used when it hit a limit: a suggestion for its cap.
struct LimitUse {
    std::int64_t at = 0;       // when it hit it, ms since epoch
    std::int64_t inShort = 0;  // in the TokenWindows::Short before
    std::int64_t inLong = 0;   // in the TokenWindows::Long before
};

// What is known of the accounts of a provider that reports no percentages.
struct TokenRecords {
    std::string provider;
    std::vector<TokenUse> uses;
    std::vector<LimitEvent> limits;        // the latest of each account, at least
    std::map<std::string, TokenCap> caps;  // by the account's name in the fleet
};

// When a limit ends by itself: when the plan resets, if the provider said so.
// It seldom does; then a short window after the limit was hit, or when the
// provider said to retry if that is later. That is a hint for the request, not
// when the plan resets, so it never ends the limit sooner.
[[nodiscard]] std::int64_t limitEnd(const LimitEvent &limit);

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

// The pools of a provider that reports no percentages: one for each account
// with a response or a limit, in order of id. An account is limited from its
// latest limit until that ends (limitEnd), or its first response after it,
// whichever is first. Its headroom is then 0, whatever its cap says; otherwise
// it is estimated from the windows it has a cap for, and not known without one.
[[nodiscard]] std::vector<Pool> tokenPoolsOf(const TokenRecords &records,
                                             const std::map<std::string, std::string> &aliases, std::int64_t now,
                                             std::int64_t freshFor);

// The pool to send new work to: the fresh one with the most headroom (the
// first by id when two tie), never a limited one or one whose headroom isn't
// known or is only estimated. Empty when there is none.
[[nodiscard]] std::string recommendedPool(const std::vector<Pool> &pools);
