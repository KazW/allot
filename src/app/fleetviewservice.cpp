#include "app/fleetviewservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

namespace {
// What was read before, standing in for an answer the hub couldn't give.
FleetViewService::View fallback(const std::optional<FleetCached> &cached, const std::string &error) {
    if (!cached)
        return {false, false, 0, {}, error};
    return {true, true, cached->fetchedAt, cached->payload, error};
}

// The provider's accounts in the pools read, each once, in their order.
FleetViewService::Accounts accountsIn(const FleetCached &read, const std::string &provider, bool stale,
                                      const std::string &error) {
    ALLOT_EXPECT(!provider.empty());
    ALLOT_EXPECT(stale || error.empty());
    FleetViewService::Accounts answer{true, stale, read.fetchedAt, {}, error};
    for (const FleetPoolRef &pool : read.pools)
        if (pool.provider == provider && !pool.account.empty()
            && std::find(answer.accounts.cbegin(), answer.accounts.cend(), pool.account) == answer.accounts.cend())
            answer.accounts.push_back(pool.account);
    return answer;
}
}  // namespace

bool FleetViewService::isFresh(const FleetCached &kept) const {
    ALLOT_EXPECT(m_freshMs >= 0);
    const std::int64_t now = m_clock.now();
    return kept.fetchedAt <= now && now - kept.fetchedAt < m_freshMs;
}

FleetViewService::View FleetViewService::status(const std::string &provider, const std::string &account,
                                                FleetReadPolicy policy) {
    ALLOT_EXPECT(!provider.empty() && !account.empty());
    if (policy != FleetReadPolicy::ForceLive) {
        const std::optional<FleetCached> kept = m_cache.loadStatus(provider, account);
        const bool fresh = kept && isFresh(*kept);
        if (kept && (fresh || policy == FleetReadPolicy::CacheOnly))
            return {true, !fresh, kept->fetchedAt, kept->payload, {}};
        if (policy == FleetReadPolicy::CacheOnly)
            return {};
    }
    const FleetFetch fetched = m_source.status(provider, account);
    View view;
    if (fetched.kind == FleetFetch::Kind::Refused) {
        view.error = fetched.error;
    } else if (fetched.kind == FleetFetch::Kind::Unreachable) {
        view = fallback(m_cache.loadStatus(provider, account), fetched.error);
    } else {
        const FleetCached now{fetched.payload, {}, m_clock.now()};
        // A cache that can't be written costs only the next read's wait, and the fallback.
        static_cast<void>(m_cache.saveStatus(provider, account, now));
        view = {true, false, now.fetchedAt, now.payload, {}};
    }
    // Once the hub was asked, an older answer is shown only with why it didn't give one now.
    ALLOT_EXPECT(!view.stale || (view.ok && !view.error.empty()));
    return view;
}

FleetViewService::Accounts FleetViewService::accounts(const std::string &provider, FleetReadPolicy policy) {
    ALLOT_EXPECT(!provider.empty());
    if (policy != FleetReadPolicy::ForceLive) {
        const std::optional<FleetCached> kept = m_cache.loadPools();
        const bool fresh = kept && isFresh(*kept);
        if (kept && (fresh || policy == FleetReadPolicy::CacheOnly))
            return accountsIn(*kept, provider, !fresh, {});
        if (policy == FleetReadPolicy::CacheOnly)
            return {};
    }
    const FleetFetch fetched = m_source.pools();
    if (fetched.kind == FleetFetch::Kind::Ok) {
        const FleetCached read{fetched.payload, fetched.pools, m_clock.now()};
        static_cast<void>(m_cache.savePools(read));
        return accountsIn(read, provider, false, {});
    }
    // A refusal is the hub's answer: nothing kept stands in for it.
    if (fetched.kind == FleetFetch::Kind::Unreachable)
        if (const std::optional<FleetCached> last = m_cache.loadPools()) {
            ALLOT_EXPECT(!fetched.error.empty());
            return accountsIn(*last, provider, true, fetched.error);
        }
    return {false, false, 0, {}, fetched.error};
}

FleetViewService::Warmed FleetViewService::warm() {
    const FleetFetch fetched = m_source.pools();
    if (fetched.kind != FleetFetch::Kind::Ok)
        return {0, 0, fetched.error};
    static_cast<void>(m_cache.savePools({fetched.payload, fetched.pools, m_clock.now()}));
    std::set<std::pair<std::string, std::string>> pools;
    for (const FleetPoolRef &pool : fetched.pools)
        if (!pool.provider.empty() && !pool.account.empty())
            pools.emplace(pool.provider, pool.account);
    Warmed warmed{pools.size(), 0, {}};
    std::string first;
    for (const auto &[provider, account] : pools) {
        const View view = status(provider, account, FleetReadPolicy::ForceLive);
        if (view.ok && !view.stale)
            continue;
        if (++warmed.failed == 1)
            first.append(provider).append("/").append(account).append(": ").append(view.error);
    }
    if (warmed.failed > 0)
        warmed.error = std::to_string(warmed.failed) + " of " + std::to_string(warmed.accounts)
                       + " fleet accounts not read, first " + first;
    ALLOT_EXPECT(warmed.failed <= warmed.accounts);
    ALLOT_EXPECT((warmed.failed == 0) == warmed.error.empty());
    return warmed;
}

std::string FleetViewService::pick(const std::vector<std::string> &accounts, const std::string &local) {
    if (accounts.empty())
        return {};
    if (!local.empty() && std::find(accounts.cbegin(), accounts.cend(), local) != accounts.cend())
        return local;
    return accounts.front();
}
