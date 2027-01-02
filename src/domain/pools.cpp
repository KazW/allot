#include "domain/pools.h"

#include "domain/contract.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {
// The latest plausible reading of each (provider, account, window).
std::map<std::tuple<std::string, std::string, std::string>, Reading>
latestOf(const std::vector<Reading> &readings, const std::map<std::string, std::string> &aliases) {
    std::map<std::tuple<std::string, std::string, std::string>, Reading> latest;
    for (const Reading &r : readings) {
        if (r.account.empty() || r.provider.empty() || r.window.empty() || !r.plausible())
            continue;
        const auto key = std::make_tuple(r.provider, fleetAccount(aliases, r.account), r.window);
        const auto found = latest.find(key);
        // Two machines can read a window in the same moment: the plan's level
        // only rises, so the higher one is the later.
        if (found == latest.end() || r.ts > found->second.ts
            || (r.ts == found->second.ts && r.percent > found->second.percent))
            latest.insert_or_assign(key, r);
    }
    // Each kept reading names its pool and window, and is the plausible one.
    ALLOT_EXPECT(std::all_of(latest.begin(), latest.end(), [](const auto &entry) {
        return !std::get<1>(entry.first).empty() && !std::get<2>(entry.first).empty() && entry.second.plausible();
    }));
    return latest;
}

// How the providers declare a window; null when none does.
[[nodiscard]] const WindowSpec *specOf(const std::vector<ProviderInfo> &providers, const std::string &provider,
                                       const std::string &window) {
    const auto found = std::find_if(providers.cbegin(), providers.cend(),
                                    [&provider](const ProviderInfo &p) { return p.id == provider; });
    return found == providers.cend() ? nullptr : found->window(window);
}

// Fills in how far into a running window its use is, against the time gone.
void pace(PoolWindow &w, const WindowSpec *spec, std::int64_t now) {
    if (spec == nullptr || spec->length <= 0)
        return;
    w.lengthSeconds = spec->length / 1000;
    if (!w.active)
        return;
    w.startedAt = w.resetsAt - spec->length;
    w.pacePercent =
        std::clamp(static_cast<double>(now - *w.startedAt) / static_cast<double>(spec->length) * 100.0, 0.0, 100.0);
    w.paceDelta = w.percent - *w.pacePercent;
    w.paceStatus = paceStatusOf(w.percent, *w.paceDelta);
    // A running window started one length before it resets, and is part way through.
    ALLOT_EXPECT(*w.startedAt + spec->length == w.resetsAt);
    ALLOT_EXPECT(*w.pacePercent >= 0.0 && *w.pacePercent <= 100.0);
}

// A window as a reading has it, labelled and paced by its declaration.
[[nodiscard]] PoolWindow windowOf(const std::string &window, const Reading &r, const WindowSpec *spec,
                                  std::int64_t now) {
    PoolWindow w;
    w.window = window;
    w.active = r.resetsAt > now;
    const bool reset = r.resetsAt > 0 && r.resetsAt <= now;
    w.percent = reset ? 0.0 : std::clamp(r.percent, 0.0, 100.0);
    w.resetsAt = r.resetsAt;
    w.at = r.ts;
    w.remaining = std::clamp(100.0 - w.percent, 0.0, 100.0);
    w.label = spec != nullptr && !spec->label.empty() ? spec->label : window;
    w.shortLabel = spec != nullptr && !spec->shortLabel.empty() ? spec->shortLabel : window;
    w.primary = spec != nullptr && spec->primary;
    pace(w, spec, now);
    // Only a running window has a pace, and only one with a start.
    ALLOT_EXPECT(w.active || (!w.startedAt && !w.pacePercent && !w.paceDelta && w.paceStatus == PaceStatus::Idle));
    ALLOT_EXPECT(w.pacePercent.has_value() == w.paceDelta.has_value());
    return w;
}

// Whether a pool's windows have all reset since its newest reading: the
// primary one has, and each other has too or was not running. Such a pool is
// known to be unused, though nothing has read it since.
[[nodiscard]] bool resetSince(const Pool &pool, std::int64_t now) {
    bool primary = false;
    for (const PoolWindow &w : pool.windows) {
        const bool reset = w.resetsAt > 0 && w.resetsAt <= now;
        const bool idle = w.resetsAt == 0 && w.percent == 0.0;
        if (!reset && !idle)
            return false;
        primary = primary || (w.primary && reset);
    }
    return primary;
}

// Fills in the tightest window, the headroom and freshness of a pool. Of
// windows with as much left, a running one is the tightest, then the primary.
void settle(Pool &pool, std::int64_t now, std::int64_t freshFor) {
    const auto tightest =
        std::max_element(pool.windows.begin(), pool.windows.end(), [](const PoolWindow &a, const PoolWindow &b) {
            return std::tie(a.percent, a.active, a.primary) < std::tie(b.percent, b.active, b.primary);
        });
    ALLOT_EXPECT(tightest != pool.windows.end());
    pool.tightest = tightest->window;
    pool.headroom = std::clamp(100.0 - tightest->percent, 0.0, 100.0);
    pool.fresh = now - pool.updatedAt <= freshFor || resetSince(pool, now);
    // No window has less left than the tightest.
    ALLOT_EXPECT(std::all_of(pool.windows.begin(), pool.windows.end(),
                             [&pool](const PoolWindow &w) { return 100.0 - w.percent >= pool.headroom; }));
}

// An account's use, latest limit and cap, whatever its machines call it.
struct TokenAccount {
    TokenUse use;
    LimitEvent limit;  // its ts is 0 when none was hit
    TokenCap cap;
};

[[nodiscard]] PoolWindow tokenWindow(const std::string &provider, const char *label, const char *shortLabel,
                                     std::int64_t length, std::int64_t tokens) {
    ALLOT_EXPECT(length > 0 && tokens >= 0);
    PoolWindow w;
    w.window = provider + "." + shortLabel;
    w.label = label;
    w.shortLabel = shortLabel;
    w.lengthSeconds = length / 1000;
    w.tokens = tokens;
    // It rolls, so it never resets and has no pace.
    ALLOT_EXPECT(!w.active && w.resetsAt == 0 && w.paceStatus == PaceStatus::Idle);
    return w;
}

// Estimates how much of a token window is used, when it has a cap (0: none).
void holdToCap(PoolWindow &w, std::int64_t cap) {
    ALLOT_EXPECT(w.tokens.has_value() && cap >= 0);
    if (cap == 0)
        return;
    w.estimated = true;
    w.percent = std::min(static_cast<double>(*w.tokens) / static_cast<double>(cap) * 100.0, 100.0);
    w.remaining = 100.0 - w.percent;
    ALLOT_EXPECT(w.percent >= 0.0 && w.remaining >= 0.0);
}

// Fills in the headroom of a pool from the windows that have a cap, if any does.
void estimate(Pool &pool) {
    ALLOT_EXPECT(!pool.metered && !pool.limited);
    for (const PoolWindow &w : pool.windows) {
        if (!w.estimated || (pool.estimated && w.remaining >= pool.headroom))
            continue;
        pool.estimated = true;
        pool.tightest = w.window;
        pool.headroom = w.remaining;
    }
    ALLOT_EXPECT(pool.estimated == !pool.tightest.empty());
    ALLOT_EXPECT(pool.headroom >= 0.0 && pool.headroom <= 100.0);
}

[[nodiscard]] Pool tokenPool(const std::string &provider, const std::string &account, const TokenAccount &known,
                             std::int64_t now, std::int64_t freshFor) {
    ALLOT_EXPECT(!provider.empty() && !account.empty());
    Pool pool;
    pool.id = provider + "-" + account;
    pool.provider = provider;
    pool.account = account;
    pool.metered = false;
    pool.windows = {tokenWindow(provider, "Last 5 hours", "5h", TokenWindows::Short, known.use.inShort),
                    tokenWindow(provider, "Last 7 days", "7d", TokenWindows::Long, known.use.inLong)};
    holdToCap(pool.windows.front(), known.cap.inShort);
    holdToCap(pool.windows.back(), known.cap.inLong);
    for (PoolWindow &w : pool.windows)
        w.at = now;
    pool.updatedAt = std::max(known.use.lastAt, known.limit.ts);
    const LimitEvent &limit = known.limit;
    pool.limited = limit.ts > 0 && known.use.lastAt <= limit.ts && now < limitEnd(limit);
    if (pool.limited) {
        pool.limitedAt = limit.ts;
        pool.retryAt = limitEnd(limit);
    } else {
        estimate(pool);
    }
    // A limit stands until it ends, however long ago it was hit.
    pool.fresh = pool.limited || now - pool.updatedAt <= freshFor;
    // A limit is known, not estimated, and leaves nothing.
    ALLOT_EXPECT(!pool.limited || (pool.headroom <= 0 && !pool.estimated));
    // Every limit has an end.
    ALLOT_EXPECT(!pool.limited || pool.retryAt > now);
    return pool;
}
}  // namespace

std::string_view paceStatusName(PaceStatus status) {
    ALLOT_EXPECT(status <= PaceStatus::Critical);
    switch (status) {
    case PaceStatus::Idle:
        return "idle";
    case PaceStatus::Under:
        return "under";
    case PaceStatus::On:
        return "on";
    case PaceStatus::Over:
        return "over";
    case PaceStatus::Critical:
        return "critical";
    }
    return "idle";
}

PaceStatus paceStatusOf(double percent, double delta) {
    PaceStatus status = PaceStatus::Under;
    if (percent >= 100.0 || delta > 15.0)
        status = PaceStatus::Critical;
    else if (delta > 5.0)
        status = PaceStatus::Over;
    else if (delta >= -5.0)
        status = PaceStatus::On;
    // A window used up is critical whatever its pace; on pace is within 5 points.
    ALLOT_EXPECT(percent < 100.0 || status == PaceStatus::Critical);
    ALLOT_EXPECT(status != PaceStatus::On || (delta >= -5.0 && delta <= 5.0));
    return status;
}

std::string fleetAccount(const std::map<std::string, std::string> &aliases, const std::string &account) {
    const auto found = aliases.find(account);
    return found == aliases.end() || found->second.empty() ? account : found->second;
}

std::vector<Pool> poolsOf(const std::vector<Reading> &readings, const std::map<std::string, std::string> &aliases,
                          std::int64_t now, std::int64_t freshFor, const std::vector<ProviderInfo> &providers) {
    std::map<std::string, Pool> byId;
    for (const auto &[key, r] : latestOf(readings, aliases)) {
        const auto &[provider, account, window] = key;
        std::string id = provider;
        id += '-';
        id += account;
        Pool &pool = byId[id];
        pool.id = id;
        pool.provider = provider;
        pool.account = account;
        pool.windows.push_back(windowOf(window, r, specOf(providers, provider, window), now));
        pool.updatedAt = std::max(pool.updatedAt, r.ts);
    }
    std::vector<Pool> pools;
    pools.reserve(byId.size());
    for (auto &[id, pool] : byId) {
        settle(pool, now, freshFor);
        pools.push_back(std::move(pool));
    }
    // One pool per id, each with a window it was read in.
    ALLOT_EXPECT(std::all_of(pools.begin(), pools.end(), [](const Pool &p) { return !p.windows.empty(); }));
    ALLOT_EXPECT(std::is_sorted(pools.begin(), pools.end(), [](const Pool &a, const Pool &b) { return a.id < b.id; }));
    // A pool is named by its provider and account: the name work is routed by.
    ALLOT_EXPECT(
        std::all_of(pools.begin(), pools.end(), [](const Pool &p) { return p.id == p.provider + "-" + p.account; }));
    return pools;
}

std::int64_t limitEnd(const LimitEvent &limit) {
    ALLOT_EXPECT(limit.ts > 0 && limit.retryAt >= 0);
    // A reset no later than the limit isn't the one that ends it.
    if (limit.resetsAt > limit.ts)
        return limit.resetsAt;
    const std::int64_t end = std::max(limit.ts + TokenWindows::Short, limit.retryAt);
    ALLOT_EXPECT(end > limit.ts && end >= limit.retryAt);
    return end;
}

std::vector<Pool> tokenPoolsOf(const TokenRecords &records, const std::map<std::string, std::string> &aliases,
                               std::int64_t now, std::int64_t freshFor) {
    const std::string &provider = records.provider;
    ALLOT_EXPECT(!provider.empty());
    std::map<std::string, TokenAccount> accounts;
    for (const TokenUse &use : records.uses) {
        if (use.account.empty())
            continue;
        TokenUse &sum = accounts[fleetAccount(aliases, use.account)].use;
        sum.inShort += use.inShort;
        sum.inLong += use.inLong;
        sum.lastAt = std::max(sum.lastAt, use.lastAt);
    }
    for (const LimitEvent &limit : records.limits) {
        if (limit.provider != provider || limit.account.empty() || limit.ts <= 0)
            continue;
        LimitEvent &latest = accounts[fleetAccount(aliases, limit.account)].limit;
        // Of two at once, one that says when the plan resets, then the longer.
        const auto rank = [](const LimitEvent &l) { return std::pair(l.resetsAt > l.ts, limitEnd(l)); };
        if (limit.ts > latest.ts || (limit.ts == latest.ts && rank(limit) > rank(latest)))
            latest = limit;
    }
    // A cap alone makes no pool: the account may be mistyped, or not used yet.
    for (auto &[account, known] : accounts)
        if (const auto cap = records.caps.find(account); cap != records.caps.end())
            known.cap = cap->second;
    std::vector<Pool> pools;
    pools.reserve(accounts.size());
    std::transform(accounts.cbegin(), accounts.cend(), std::back_inserter(pools),
                   [&](const auto &entry) { return tokenPool(provider, entry.first, entry.second, now, freshFor); });
    // One pool for each account, in order.
    ALLOT_EXPECT(pools.size() == accounts.size());
    ALLOT_EXPECT(std::is_sorted(pools.begin(), pools.end(), [](const Pool &a, const Pool &b) { return a.id < b.id; }));
    return pools;
}

std::string recommendedPool(const std::vector<Pool> &pools) {
    const Pool *best = nullptr;
    for (const Pool &pool : pools)
        if (pool.fresh && pool.metered && !pool.limited && (best == nullptr || pool.headroom > best->headroom))
            best = &pool;
    // Only a fresh pool is ever recommended, and never one at its limit.
    ALLOT_EXPECT(best == nullptr || (best->fresh && !best->limited));
    return best == nullptr ? std::string() : best->id;
}
