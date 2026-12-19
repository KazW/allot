#include "app/hubservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <iterator>
#include <optional>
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

// The items that are well-formed, and how many were not.
template <typename T> std::vector<T> keep(const std::vector<T> &items, int *refused) {
    std::vector<T> kept;
    std::copy_if(items.begin(), items.end(), std::back_inserter(kept), [](const T &item) { return wellFormed(item); });
    *refused += static_cast<int>(items.size() - kept.size());
    return kept;
}
}  // namespace

IngestCount HubService::ingest(const IngestBatch &batch, bool *stored) {
    *stored = false;
    IngestCount count;
    if (batch.machine.empty()) {
        count.refused = static_cast<int>(batch.messages.size() + batch.readings.size());
        return count;
    }
    IngestBatch kept{batch.machine, keep(batch.messages, &count.refused), keep(batch.readings, &count.refused)};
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
                 && written->readings <= static_cast<int>(kept.readings.size()));
    count.messages = written->messages;
    count.readings = written->readings;
    count.duplicates =
        static_cast<int>(kept.messages.size() + kept.readings.size()) - written->messages - written->readings;
    // Every item is either stored, already there, or refused.
    ALLOT_EXPECT(count.messages + count.readings + count.duplicates + count.refused
                 == static_cast<int>(batch.messages.size() + batch.readings.size()));
    return count;
}

HubService::PoolsAnswer HubService::pools() const {
    PoolsAnswer answer;
    answer.at = m_clock.now();
    // Read once: the setting can change between two reads.
    const std::int64_t configured = m_store.freshFor();
    answer.freshFor = configured > 0 ? configured : FreshFor;
    answer.pools = poolsOf(m_store.latestReadings(), m_store.accountAliases(), answer.at, answer.freshFor, m_providers);
    answer.recommended = recommendedPool(answer.pools);
    ALLOT_EXPECT(answer.freshFor > 0);
    // The recommendation is one of the pools, and a fresh one.
    ALLOT_EXPECT(answer.recommended.empty()
                 || std::any_of(answer.pools.begin(), answer.pools.end(),
                                [&answer](const Pool &p) { return p.id == answer.recommended && p.fresh; }));
    return answer;
}
