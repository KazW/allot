#pragma once

#include "app/projectnames.h"
#include "domain/clock.h"
#include "domain/fit_cache.h"
#include "domain/hub_store.h"
#include "domain/report.h"
#include "domain/usage_store.h"
#include "domain/window.h"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

// The report of one account over every machine's usage: what a machine's own
// report is, from the hub's rows. The hub runs no coding agent, so all it
// knows of a provider is its declaration, and of its accounts what the
// machines pushed, under their names in the fleet.
class FleetReports {
  public:
    // What the machines pushed, and what reports remember between calls.
    // `usage` keys each session as `hub` does, one machine's apart from
    // another's, so no machine's responses change whose another's were.
    struct Stores {
        const HubStore &hub;
        const UsageReader &usage;
        FitCache &cache;
    };
    FleetReports(std::vector<ProviderInfo> providers, const Stores &stores, const ProjectNames &names,
                 const Clock &clock)
        : m_providers(std::move(providers)), m_stores(stores), m_names(names), m_clock(clock) {}

    // Why there is no report.
    enum class Problem : std::uint8_t { None, NoSuchProvider, NoSuchAccount };
    struct Answer {
        std::optional<Report> report;  // none: see problem
        Problem problem = Problem::None;
        std::set<std::string> known;                   // with a problem: the providers or accounts there are
        std::map<std::string, std::int64_t> machines;  // when each machine last pushed
    };
    // The report of an account, by the name it has in the fleet. Usage that
    // no machine named an account for is in nobody's.
    [[nodiscard]] Answer status(const std::string &provider, const std::string &account) const;

  private:
    std::vector<ProviderInfo> m_providers;
    Stores m_stores;
    const ProjectNames &m_names;
    const Clock &m_clock;
};
