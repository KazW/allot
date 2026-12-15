#include "domain/pools.h"

#include "domain/contract.h"

#include <algorithm>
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

// Fills in the tightest window, the headroom and freshness of a pool.
void settle(Pool &pool, std::int64_t now, std::int64_t freshFor) {
    const auto tightest =
        std::max_element(pool.windows.begin(), pool.windows.end(),
                         [](const PoolWindow &a, const PoolWindow &b) { return a.percent < b.percent; });
    ALLOT_EXPECT(tightest != pool.windows.end());
    pool.tightest = tightest->window;
    pool.headroom = std::clamp(100.0 - tightest->percent, 0.0, 100.0);
    pool.fresh = now - pool.updatedAt <= freshFor;
    // No window has less left than the tightest.
    ALLOT_EXPECT(std::all_of(pool.windows.begin(), pool.windows.end(),
                             [&pool](const PoolWindow &w) { return 100.0 - w.percent >= pool.headroom; }));
}
}  // namespace

std::string fleetAccount(const std::map<std::string, std::string> &aliases, const std::string &account) {
    const auto found = aliases.find(account);
    return found == aliases.end() || found->second.empty() ? account : found->second;
}

std::vector<Pool> poolsOf(const std::vector<Reading> &readings, const std::map<std::string, std::string> &aliases,
                          std::int64_t now, std::int64_t freshFor) {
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
        const bool reset = r.resetsAt > 0 && r.resetsAt <= now;
        pool.windows.push_back({window, reset ? 0.0 : std::clamp(r.percent, 0.0, 100.0), r.resetsAt, r.ts});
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

std::string recommendedPool(const std::vector<Pool> &pools) {
    const Pool *best = nullptr;
    for (const Pool &pool : pools)
        if (pool.fresh && (best == nullptr || pool.headroom > best->headroom))
            best = &pool;
    // Only a fresh pool is ever recommended.
    ALLOT_EXPECT(best == nullptr || best->fresh);
    return best == nullptr ? std::string() : best->id;
}
