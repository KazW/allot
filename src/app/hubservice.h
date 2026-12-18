#pragma once

#include "domain/clock.h"
#include "domain/hub_store.h"
#include "domain/pools.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// The hub's side of the fleet: takes in what machines push, and answers how
// much of each pool (one account of one plan) is left.
class HubService {
  public:
    // A pool read within this long is fresh enough to route work by, unless
    // the hub's database sets another (HubStore::freshFor).
    static constexpr std::int64_t FreshFor = 6LL * 60 * 60 * 1000;

    // `providers` declare the windows the pools are paced by.
    HubService(HubStore &store, const Clock &clock, std::vector<ProviderInfo> providers = {})
        : m_store(store), m_clock(clock), m_providers(std::move(providers)) {}

    // Keeps what is well-formed of a push and counts the rest as refused: a
    // response needs a provider, an id and a project; a reading a provider, a
    // window, a source and plausible numbers (no negative percent); a session account a provider, a session
    // and an account. Nothing is kept from a push without a machine, or when
    // storing fails (the machine sends it again).
    [[nodiscard]] IngestCount ingest(const IngestBatch &batch, bool *stored);

    struct PoolsAnswer {
        std::vector<Pool> pools;
        std::string recommended;  // empty: no pool is fresh
        std::int64_t at = 0;
        std::int64_t freshFor = 0;  // ms
    };
    [[nodiscard]] PoolsAnswer pools() const;

    // Whether the hub can do its work: its store answers.
    [[nodiscard]] bool healthy() const { return m_store.usable(); }

  private:
    HubStore &m_store;
    const Clock &m_clock;
    std::vector<ProviderInfo> m_providers;
};
