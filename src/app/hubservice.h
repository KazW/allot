#pragma once

#include "domain/clock.h"
#include "domain/hub_store.h"
#include "domain/pools.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// What the pools are worked out from, read once by whoever asks: a hub's
// reports use the same rows for more.
struct PoolBasis {
    PoolBasis() = delete;                               // an aggregate, filled by brace initialisation (C++17)
    const std::map<std::string, std::string> &aliases;  // HubStore::accountAliases
    const std::vector<Reading> &latest;                 // HubStore::latestReadings
    std::int64_t now;
    std::int64_t freshFor;
};
// Every pool the hub knows, in order of id: the metered plans' from their
// readings, and the token provider's accounts from their usage and limits.
[[nodiscard]] std::vector<Pool> fleetPools(const HubStore &store, const std::vector<ProviderInfo> &providers,
                                           const std::string &tokenProvider, const PoolBasis &basis);

// The hub's side of the fleet: takes in what machines push, and answers how
// much of each pool (one account of one plan) is left.
class HubService {
  public:
    // A pool read within this long is fresh enough to route work by, unless
    // the hub's database sets another (HubStore::freshFor).
    static constexpr std::int64_t FreshFor = 6LL * 60 * 60 * 1000;

    // `providers` declare the windows the pools are paced by.
    // `tokenProvider` is the one whose plan reports no percentages, if any.
    HubService(HubStore &store, const Clock &clock, std::vector<ProviderInfo> providers = {},
               std::string tokenProvider = {})
        : m_store(store), m_clock(clock), m_providers(std::move(providers)), m_tokenProvider(std::move(tokenProvider)) {
    }

    // Keeps what is well-formed of a push and counts the rest as refused: a
    // response needs a provider, an id and a project; a reading a provider, a
    // window, a source and plausible numbers (no negative percent); a limit a
    // provider, an account and plausible times, and the machine must push usage
    // for that account (in this push or an earlier one). Nothing is kept from a push without a machine, or when
    // storing fails (the machine sends it again).
    [[nodiscard]] IngestCount ingest(const IngestBatch &batch, bool *stored);

    struct PoolsAnswer {
        std::vector<Pool> pools;
        std::string recommended;  // empty: no pool is fresh
        std::int64_t at = 0;
        std::int64_t freshFor = 0;  // ms
    };
    [[nodiscard]] PoolsAnswer pools() const;

    // What an account of the token provider (by its name in the fleet) had
    // used at each limit it hit, oldest first: suggestions for its cap.
    // Nothing when the hub knows no such account.
    [[nodiscard]] std::optional<std::vector<LimitUse>> calibrate(const std::string &account) const;

    // Whether the hub can do its work: its store answers.
    [[nodiscard]] bool healthy() const { return m_store.usable(); }

  private:
    HubStore &m_store;
    const Clock &m_clock;
    std::vector<ProviderInfo> m_providers;
    std::string m_tokenProvider;
};
