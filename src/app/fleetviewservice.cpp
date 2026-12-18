#include "app/fleetviewservice.h"

#include "domain/contract.h"

#include <algorithm>

namespace {
// What was read before, standing in for an answer the hub couldn't give.
FleetViewService::View fallback(const std::optional<FleetCached> &cached, const std::string &error) {
    if (!cached)
        return {false, false, 0, {}, error};
    return {true, true, cached->fetchedAt, cached->payload, error};
}
}  // namespace

FleetViewService::View FleetViewService::status(const std::string &provider, const std::string &account) {
    ALLOT_EXPECT(!provider.empty() && !account.empty());
    const FleetFetch fetched = m_source.status(provider, account);
    View view;
    if (fetched.kind == FleetFetch::Kind::Refused) {
        view.error = fetched.error;
    } else if (fetched.kind == FleetFetch::Kind::Unreachable) {
        view = fallback(m_cache.loadStatus(provider, account), fetched.error);
    } else {
        const FleetCached now{fetched.payload, {}, m_clock.now()};
        // A cache that can't be written costs only the fallback next time.
        static_cast<void>(m_cache.saveStatus(provider, account, now));
        view = {true, false, now.fetchedAt, now.payload, {}};
    }
    // An older answer is shown only with why the hub didn't give one now.
    ALLOT_EXPECT(!view.stale || (view.ok && !view.error.empty()));
    return view;
}

FleetViewService::Accounts FleetViewService::accounts(const std::string &provider) {
    ALLOT_EXPECT(!provider.empty());
    const FleetFetch fetched = m_source.pools();
    std::optional<FleetCached> read;
    Accounts answer;
    if (fetched.kind == FleetFetch::Kind::Ok) {
        read = FleetCached{fetched.payload, fetched.pools, m_clock.now()};
        static_cast<void>(m_cache.savePools(*read));
    } else {
        answer.error = fetched.error;
        if (fetched.kind == FleetFetch::Kind::Unreachable)
            read = m_cache.loadPools();
        answer.stale = read.has_value();
    }
    ALLOT_EXPECT(!answer.stale || (read && !answer.error.empty()));
    if (!read)
        return answer;
    answer.ok = true;
    answer.fetchedAt = read->fetchedAt;
    for (const FleetPoolRef &pool : read->pools)
        if (pool.provider == provider && !pool.account.empty()
            && std::find(answer.accounts.cbegin(), answer.accounts.cend(), pool.account) == answer.accounts.cend())
            answer.accounts.push_back(pool.account);
    return answer;
}

std::string FleetViewService::pick(const std::vector<std::string> &accounts, const std::string &local) {
    if (accounts.empty())
        return {};
    if (!local.empty() && std::find(accounts.cbegin(), accounts.cend(), local) != accounts.cend())
        return local;
    return accounts.front();
}
