#include "app/hubservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
[[nodiscard]] bool wellFormed(const PushedMessage &m) {
    return !m.provider.empty() && !m.message.id.empty() && !m.message.project.empty() && m.message.ts >= 0
           && m.message.ts <= Reading::MaxTime;
}

[[nodiscard]] bool wellFormed(const Reading &r) {
    return !r.provider.empty() && !r.window.empty() && !r.source.empty() && r.plausible() && r.percent >= 0;
}

[[nodiscard]] bool wellFormed(const LimitEvent &l) {
    return !l.provider.empty() && !l.account.empty() && l.ts > 0 && l.ts <= Reading::MaxTime && l.retryAt >= 0
           && l.retryAt <= Reading::MaxTime && l.resetsAt >= 0 && l.resetsAt <= Reading::MaxTime;
}

// The items that are well-formed, and how many were not.
template <typename T> std::vector<T> keep(const std::vector<T> &items, int *refused) {
    std::vector<T> kept;
    std::copy_if(items.begin(), items.end(), std::back_inserter(kept), [](const T &item) { return wellFormed(item); });
    *refused += static_cast<int>(items.size() - kept.size());
    return kept;
}

// Drops the limits of accounts the machine pushes no usage for, in this batch
// or before, so it can only hold back an account it works with; how many.
int dropOthersLimits(const HubStore &store, IngestBatch &batch) {
    ALLOT_EXPECT(!batch.machine.empty());
    std::map<std::pair<std::string, std::string>, bool> own;
    std::transform(batch.messages.begin(), batch.messages.end(), std::inserter(own, own.end()),
                   [](const PushedMessage &m) { return std::pair(std::pair(m.provider, m.account), true); });
    const std::size_t given = batch.limits.size();
    const auto others = [&store, &batch, &own](const LimitEvent &l) {
        const auto [entry, added] = own.try_emplace({l.provider, l.account}, false);
        if (added)
            entry->second = store.hasUsageOf(l, batch.machine);
        return !entry->second;
    };
    batch.limits.erase(std::remove_if(batch.limits.begin(), batch.limits.end(), others), batch.limits.end());
    ALLOT_EXPECT(batch.limits.size() <= given);
    return static_cast<int>(given - batch.limits.size());
}
}  // namespace

IngestCount HubService::ingest(const IngestBatch &batch, bool *stored) {
    *stored = false;
    IngestCount count;
    if (batch.machine.empty()) {
        count.refused = static_cast<int>(batch.messages.size() + batch.readings.size() + batch.limits.size());
        return count;
    }
    IngestBatch kept{batch.machine, keep(batch.messages, &count.refused), keep(batch.readings, &count.refused),
                     keep(batch.limits, &count.refused)};
    count.refused += dropOthersLimits(m_store, kept);
    // Only what is well-formed goes to the store.
    ALLOT_EXPECT(
        std::all_of(kept.readings.begin(), kept.readings.end(), [](const Reading &r) { return wellFormed(r); }));
    const std::optional<IngestWritten> written = m_store.ingest(kept, m_clock.now());
    if (!written)
        return IngestCount{0, 0, 0, count.refused};
    *stored = true;
    // A store writes no more rows than it was given.
    ALLOT_EXPECT(written->messages >= 0 && written->readings >= 0
                 && written->messages <= static_cast<int>(kept.messages.size())
                 && written->readings <= static_cast<int>(kept.readings.size()) && written->limits >= 0
                 && written->limits <= static_cast<int>(kept.limits.size()));
    count.messages = written->messages;
    count.readings = written->readings;
    count.limits = written->limits;
    count.duplicates = static_cast<int>(kept.messages.size() + kept.readings.size() + kept.limits.size())
                       - written->messages - written->readings - written->limits;
    // Every item is either stored, already there, or refused.
    ALLOT_EXPECT(count.messages + count.readings + count.limits + count.duplicates + count.refused
                 == static_cast<int>(batch.messages.size() + batch.readings.size() + batch.limits.size()));
    return count;
}

std::vector<Pool> fleetPools(const HubStore &store, const std::vector<ProviderInfo> &providers,
                             const std::string &tokenProvider, const PoolBasis &basis) {
    ALLOT_EXPECT(basis.freshFor > 0);
    std::vector<Pool> pools = poolsOf(basis.latest, basis.aliases, basis.now, basis.freshFor, providers);
    if (tokenProvider.empty())
        return pools;
    // Its plan has no readings; should a machine push some, they make no second pool.
    pools.erase(std::remove_if(pools.begin(), pools.end(),
                               [&tokenProvider](const Pool &pool) { return pool.provider == tokenProvider; }),
                pools.end());
    std::vector<Pool> counted = tokenPoolsOf({tokenProvider, store.tokenUse(tokenProvider, basis.now),
                                              store.latestLimits(tokenProvider), store.tokenCaps(tokenProvider)},
                                             basis.aliases, basis.now, basis.freshFor);
    pools.insert(pools.end(), std::make_move_iterator(counted.begin()), std::make_move_iterator(counted.end()));
    const auto byId = [](const Pool &a, const Pool &b) { return a.id < b.id; };
    std::sort(pools.begin(), pools.end(), byId);
    ALLOT_EXPECT(std::is_sorted(pools.cbegin(), pools.cend(), byId));
    return pools;
}

HubService::PoolsAnswer HubService::pools() const {
    PoolsAnswer answer;
    answer.at = m_clock.now();
    // Read once: the setting can change between two reads.
    const std::int64_t configured = m_store.freshFor();
    answer.freshFor = configured > 0 ? configured : FreshFor;
    const std::map<std::string, std::string> aliases = m_store.accountAliases();
    const std::vector<Reading> latest = m_store.latestReadings();
    answer.pools = fleetPools(m_store, m_providers, m_tokenProvider, {aliases, latest, answer.at, answer.freshFor});
    answer.recommended = recommendedPool(answer.pools);
    ALLOT_EXPECT(answer.freshFor > 0);
    // The recommendation is one of the pools, and a fresh one.
    ALLOT_EXPECT(answer.recommended.empty()
                 || std::any_of(answer.pools.begin(), answer.pools.end(),
                                [&answer](const Pool &p) { return p.id == answer.recommended && p.fresh; }));
    return answer;
}

std::optional<std::vector<LimitUse>> HubService::calibrate(const std::string &account) const {
    ALLOT_EXPECT(!m_tokenProvider.empty());
    const std::vector<Pool> known = pools().pools;
    if (std::none_of(known.begin(), known.end(),
                     [this, &account](const Pool &p) { return p.provider == m_tokenProvider && p.account == account; }))
        return std::nullopt;
    const std::map<std::string, std::string> aliases = m_store.accountAliases();
    // Several agents refused in one moment hit one limit.
    std::set<std::int64_t> times;
    for (const LimitEvent &limit : m_store.limits(m_tokenProvider))
        if (fleetAccount(aliases, limit.account) == account)
            times.insert(limit.ts);
    std::vector<LimitUse> found;
    found.reserve(times.size());
    for (const std::int64_t at : times) {
        LimitUse sum;
        sum.at = at;
        for (const TokenUse &use : m_store.tokenUse(m_tokenProvider, at)) {
            if (fleetAccount(aliases, use.account) != account)
                continue;
            sum.inShort += use.inShort;
            sum.inLong += use.inLong;
        }
        // The short window is the end of the long one.
        ALLOT_EXPECT(sum.inShort <= sum.inLong);
        found.push_back(sum);
    }
    ALLOT_EXPECT(found.size() == times.size());
    return found;
}
