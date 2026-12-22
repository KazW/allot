#include "domain/select.h"

#include "domain/contract.h"

#include <algorithm>
#include <array>
#include <limits>
#include <numeric>
#include <tuple>
#include <utility>

namespace {
constexpr std::array<std::pair<SelectStrategy, std::string_view>, 3> StrategyNames{{
    {SelectStrategy::DrainSoonestReset, "drain_soonest_reset"},
    {SelectStrategy::Sequential, "sequential"},
    {SelectStrategy::Balance, "balance"},
}};

constexpr std::array<std::pair<CandidateTier, std::string_view>, 3> TierNames{{
    {CandidateTier::Subscription, "subscription"},
    {CandidateTier::Overflow, "overflow"},
    {CandidateTier::Overflow, "api"},
}};

template <typename Names, typename Value> std::string_view nameOf(const Names &names, Value value) {
    const auto found =
        std::find_if(names.cbegin(), names.cend(), [value](const auto &entry) { return entry.first == value; });
    // Every value has its name.
    ALLOT_EXPECT(found != names.cend());
    return found->second;
}

template <typename Value, typename Names>
[[nodiscard]] std::optional<Value> named(const Names &names, std::string_view name) {
    const auto found =
        std::find_if(names.cbegin(), names.cend(), [name](const auto &entry) { return entry.second == name; });
    return found != names.cend() ? std::optional<Value>(found->first) : std::nullopt;
}

// A pool's reading of a window; none when it has none.
[[nodiscard]] const PoolWindow *readingOf(const Pool *pool, const std::string &window) {
    if (pool == nullptr)
        return nullptr;
    const auto found = std::find_if(pool->windows.cbegin(), pool->windows.cend(),
                                    [&window](const PoolWindow &w) { return w.window == window; });
    return found != pool->windows.cend() ? &*found : nullptr;
}

// Whether a burst window holds the candidate or is nearly spent.
[[nodiscard]] bool spills(const CandidateState &state) {
    // Only a subscription's windows meter it.
    ALLOT_EXPECT(state.candidate.tier == CandidateTier::Subscription);
    const bool spilling = std::any_of(state.windows.cbegin(), state.windows.cend(), [&state](const SelectWindow &w) {
        if (w.length <= 0 || w.length > ShortWindowLength)
            return false;
        const auto &held = state.decision.windows;
        const bool holds = std::find(held.cbegin(), held.cend(), w.window) != held.cend();
        return w.percent >= SpilloverPercent || holds;
    });
    // A candidate spills over only by a window it has.
    ALLOT_EXPECT(!spilling || !state.windows.empty());
    return spilling;
}

// Fills in what follows from a known candidate's windows.
void settle(CandidateState &state) {
    // Only what the hub has a report of has windows to go by.
    ALLOT_EXPECT(state.known);
    const auto longest =
        std::max_element(state.windows.cbegin(), state.windows.cend(),
                         [](const SelectWindow &a, const SelectWindow &b) { return a.length < b.length; });
    const bool anyRead =
        std::any_of(state.windows.cbegin(), state.windows.cend(), [](const SelectWindow &w) { return w.read; });
    if (longest != state.windows.cend()) {
        state.longest = longest->window;
        state.coldStart = longest->onUse && !longest->active;
        state.resetsAt = longest->resetsAt;
    }
    if (!state.windows.empty() && (state.fresh() || anyRead)) {
        const double used =
            std::accumulate(state.windows.cbegin(), state.windows.cend(), 0.0,
                            [](double most, const SelectWindow &w) { return std::max(most, w.percent); });
        state.headroom = std::clamp(100.0 - used, 0.0, 100.0);
    }
    if (state.decision.limited.value_or(false))
        state.headroom = 0.0;
    if (!state.decision.allow)
        state.resetsAt = state.decision.resetsAt;
    state.spillover = state.fresh() && spills(state);
    // Headroom is a percent; a cold start is of a window the candidate has.
    ALLOT_EXPECT(!state.headroom || (*state.headroom >= 0 && *state.headroom <= 100));
    ALLOT_EXPECT(!state.coldStart || !state.longest.empty());
}

// Where a candidate falls, best first.
enum class Bucket : std::uint8_t { Fresh, Stale, Overflow, Held };

Bucket bucketOf(const CandidateState &state) {
    if (!state.decision.allow)
        return Bucket::Held;
    if (state.candidate.tier == CandidateTier::Overflow)
        return Bucket::Overflow;
    return state.known && state.fresh() ? Bucket::Fresh : Bucket::Stale;
}

// A reset to sort by: the earliest first, none last.
std::int64_t resetKey(std::int64_t resetsAt) {
    return resetsAt > 0 ? resetsAt : std::numeric_limits<std::int64_t>::max();
}

using RankKey = std::tuple<Bucket, bool, bool, std::int64_t, double, std::size_t>;

RankKey rankKey(const CandidateState &s, SelectOptions options) {
    const Bucket bucket = bucketOf(s);
    // Held is exactly what may not start; fresh is only what the hub has read.
    ALLOT_EXPECT((bucket == Bucket::Held) == !s.decision.allow);
    ALLOT_EXPECT(bucket != Bucket::Fresh || s.known);
    if (bucket == Bucket::Held)
        return {bucket, false, false, resetKey(s.resetsAt), 0.0, s.order};
    if (bucket != Bucket::Fresh)
        return {bucket, false, false, 0, 0.0, s.order};
    const bool cold = options.avoidColdStart && s.coldStart;
    const double fewerLeft = -s.headroom.value_or(0);
    switch (options.strategy) {
    case SelectStrategy::DrainSoonestReset:
        return {bucket, s.spillover, cold, resetKey(s.resetsAt), fewerLeft, s.order};
    case SelectStrategy::Balance:
        return {bucket, s.spillover, cold, 0, fewerLeft, s.order};
    case SelectStrategy::Sequential:
        break;
    }
    return {bucket, s.spillover, cold, 0, 0.0, s.order};
}
}  // namespace

std::optional<SelectStrategy> strategyNamed(std::string_view name) {
    return named<SelectStrategy>(StrategyNames, name);
}

std::string_view strategyName(SelectStrategy strategy) { return nameOf(StrategyNames, strategy); }

std::optional<CandidateTier> tierNamed(std::string_view name) { return named<CandidateTier>(TierNames, name); }

std::string_view tierName(CandidateTier tier) { return nameOf(TierNames, tier); }

std::vector<SelectWindow> candidateWindows(const Report &report, const std::string &group, const Pool *pool) {
    const std::vector<const WindowState *> counted = dispatchWindows(report, group);
    std::vector<SelectWindow> windows;
    windows.reserve(counted.size());
    for (const WindowState *state : counted) {
        SelectWindow w;
        w.window = state->spec.id;
        w.length = state->spec.length;
        w.onUse = state->spec.reset == WindowSpec::Reset::OnUse;
        if (const PoolWindow *read = readingOf(pool, w.window)) {
            w.read = true;
            w.percent = read->percent;
            w.resetsAt = state->spec.nextReset(read->resetsAt, report.now);
        }
        w.active = !w.onUse || w.resetsAt > 0 || w.percent > 0;
        windows.push_back(std::move(w));
    }
    // Each window once, at most every one; one that isn't running has nothing used in it.
    ALLOT_EXPECT(windows.size() <= report.windows.size());
    ALLOT_EXPECT(std::all_of(windows.cbegin(), windows.cend(),
                             [](const SelectWindow &w) { return w.active || w.percent <= 0; }));
    return windows;
}

CandidateState knownCandidate(const SelectCandidate &candidate, std::size_t order, const DispatchDecision &decision,
                              std::vector<SelectWindow> windows) {
    // Only a subscription is held to its windows.
    ALLOT_EXPECT(candidate.tier == CandidateTier::Subscription);
    CandidateState state;
    state.candidate = candidate;
    state.order = order;
    state.known = true;
    state.decision = decision;
    state.windows = std::move(windows);
    settle(state);
    // A candidate held is held until a reset, if one is known.
    ALLOT_EXPECT(state.decision.allow || state.resetsAt == decision.resetsAt);
    return state;
}

CandidateState unknownCandidate(const SelectCandidate &candidate, std::size_t order, Priority priority) {
    CandidateState state;
    state.candidate = candidate;
    state.order = order;
    state.decision.priority = priority;
    state.decision.fresh = false;
    state.decision.allow = true;
    // A candidate is named, and one the hub doesn't know may start.
    ALLOT_EXPECT(!state.candidate.id.empty());
    ALLOT_EXPECT(!state.known && state.decision.verdict == BudgetVerdict::Ok);
    return state;
}

CandidateState overflowCandidate(const SelectCandidate &candidate, std::size_t order, Priority priority) {
    // Overflow is no plan's to hold.
    ALLOT_EXPECT(candidate.tier == CandidateTier::Overflow);
    CandidateState state = unknownCandidate(candidate, order, priority);
    state.decision.fresh = true;
    // Overflow always may start, as if fresh.
    ALLOT_EXPECT(state.fresh() && state.decision.allow);
    return state;
}

std::vector<CandidateState> rankCandidates(std::vector<CandidateState> candidates, SelectOptions options) {
    const std::size_t count = candidates.size();
    std::stable_sort(candidates.begin(), candidates.end(), [options](const CandidateState &a, const CandidateState &b) {
        return rankKey(a, options) < rankKey(b, options);
    });
    // The ones that may start come first.
    ALLOT_EXPECT(std::is_partitioned(candidates.cbegin(), candidates.cend(),
                                     [](const CandidateState &s) { return s.decision.allow; }));
    // Every candidate, once.
    ALLOT_EXPECT(candidates.size() == count);
    return candidates;
}

Selection summarizeSelection(const std::vector<CandidateState> &ranked) {
    // A choice is among some candidates.
    ALLOT_EXPECT(!ranked.empty());
    Selection selection;
    const CandidateState &first = ranked.front();
    selection.allow = first.decision.allow;
    selection.verdict = first.decision.verdict;
    selection.fresh = first.fresh();
    if (selection.allow)
        return selection;
    // None may start: the worst holds, and the first to free up is the earliest reset.
    for (const CandidateState &s : ranked) {
        selection.verdict = std::max(selection.verdict, s.decision.verdict);
        if (s.resetsAt > 0 && (selection.resetsAt == 0 || s.resetsAt < selection.resetsAt))
            selection.resetsAt = s.resetsAt;
    }
    // Only fresh readings hold anything.
    ALLOT_EXPECT(selection.fresh);
    ALLOT_EXPECT(selection.verdict != BudgetVerdict::Ok);
    return selection;
}
