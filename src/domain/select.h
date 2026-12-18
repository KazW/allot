#pragma once

#include "domain/dispatch.h"
#include "domain/pools.h"
#include "domain/report.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Choosing the account to start work on, among the ones a dispatcher could
// use: each candidate is held to the dispatch check (decideDispatch), and the
// ones that may start are ranked by a strategy, so one plan is spent before
// its window resets instead of every plan a little.

// How to order the candidates that may start, among the fresh ones.
enum class SelectStrategy : std::uint8_t {
    DrainSoonestReset,  // the one whose longest window resets first, so what it has left isn't lost
    Sequential,         // the dispatcher's own order
    Balance             // the one with the most left
};

// What a candidate is paid for by: a plan's subscription, metered by its
// windows, or unmetered overflow (an API key) for when no plan may start.
enum class CandidateTier : std::uint8_t { Subscription, Overflow };

// "drain_soonest_reset", "sequential", "balance"; none for any other name.
[[nodiscard]] std::optional<SelectStrategy> strategyNamed(std::string_view name);
[[nodiscard]] std::string_view strategyName(SelectStrategy strategy);
// "subscription", "overflow" (or "api"); none for any other name.
[[nodiscard]] std::optional<CandidateTier> tierNamed(std::string_view name);
[[nodiscard]] std::string_view tierName(CandidateTier tier);

// A window this long or shorter is a burst window: once it is nearly spent,
// work goes to an account that has some left of its own.
constexpr std::int64_t ShortWindowLength = 6LL * 3600 * 1000;
constexpr double SpilloverPercent = 80;

// One account the dispatcher could start the work on.
struct SelectCandidate {
    std::string id;  // the dispatcher's, opaque
    std::string provider;
    std::string account;
    std::string group;  // the model family the work runs on (see DispatchQuery)
    CandidateTier tier = CandidateTier::Subscription;
};

// One window a candidate's work counts towards, as last read.
struct SelectWindow {
    std::string window;
    double percent = 0;         // used, 0-100; 0 when not read or once reset
    std::int64_t resetsAt = 0;  // ms since epoch, in the future; 0: none running or not known
    std::int64_t length = 0;    // ms
    bool onUse = false;         // it starts with the next response (WindowSpec::Reset::OnUse)
    bool read = false;          // the pool has a reading of it
    // Running now: a scheduled window always is; a start-on-use one once
    // something was sent in it and it hasn't reset.
    bool active = true;
};

// A candidate as the hub sees it.
struct CandidateState {
    SelectCandidate candidate;
    std::size_t order = 0;  // its place in the dispatcher's list
    bool known = false;     // the hub has a report of the account
    DispatchDecision decision;
    std::vector<SelectWindow> windows;
    std::string longest;             // the longest window's id; empty: none
    std::optional<double> headroom;  // percent left on the tightest window; none: not known, or overflow
    // The reset that matters: of the windows that hold it when it may not
    // start, else of the longest window. 0: none, or not known.
    std::int64_t resetsAt = 0;
    bool coldStart = false;  // the longest window starts on use and hasn't started
    bool spillover = false;  // a burst window is nearly spent, or holds it
    // Whether the hub goes by its readings: a known account read recently, or overflow.
    [[nodiscard]] bool fresh() const { return decision.fresh; }
};

// The windows that count `group`'s work in an account's report, as the
// account's pool last read them (none: nothing read). A window with no
// reading in a pool that has others is one nothing was sent in yet.
[[nodiscard]] std::vector<SelectWindow> candidateWindows(const Report &report, const std::string &group,
                                                         const Pool *pool);

// A subscription the hub has a report of, decided and with its windows.
[[nodiscard]] CandidateState knownCandidate(const SelectCandidate &candidate, std::size_t order,
                                            const DispatchDecision &decision, std::vector<SelectWindow> windows);
// A subscription the hub knows nothing of: it may start (fail-open), as stale.
[[nodiscard]] CandidateState unknownCandidate(const SelectCandidate &candidate, std::size_t order, Priority priority);
// Overflow: unmetered, so it may always start.
[[nodiscard]] CandidateState overflowCandidate(const SelectCandidate &candidate, std::size_t order, Priority priority);

struct SelectOptions {
    SelectStrategy strategy = SelectStrategy::DrainSoonestReset;
    bool avoidColdStart = true;  // an account already running before one whose window hasn't started
};

// The candidates, best first: the ones that may start before the ones that
// may not; of those, fresh subscriptions (a burst window to spare first, a
// running window first when avoiding cold starts, then by the strategy),
// then stale or unknown ones and overflow in the dispatcher's order. The ones
// held go by which frees up first.
[[nodiscard]] std::vector<CandidateState> rankCandidates(std::vector<CandidateState> candidates, SelectOptions options);

// The choice, over ranked candidates.
struct Selection {
    bool allow = false;                         // the first ranked may start
    BudgetVerdict verdict = BudgetVerdict::Ok;  // the first's; when none may start, the worst
    bool fresh = false;                         // the first's; when none may start, true
    std::int64_t resetsAt = 0;  // when none may start: the first of the resets that would let one; else 0
};
[[nodiscard]] Selection summarizeSelection(const std::vector<CandidateState> &ranked);
