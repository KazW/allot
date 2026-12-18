#pragma once

#include "app/projectnames.h"
#include "domain/budget_store.h"
#include "domain/clock.h"
#include "domain/dispatch.h"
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

struct ReportRequest;

// The report of one account over every machine's usage: what a machine's own
// report is, from the hub's rows, held to the hub's own budgets. The hub runs
// no coding agent, so all it knows of a provider is its declaration, and of
// its accounts what the machines pushed, under their names in the fleet.
class FleetReports {
  public:
    // What the machines pushed, what reports remember between calls, and
    // the hub's budgets, read again for every answer so a change counts at
    // once. `usage` keys each session as `hub` does, one machine's apart from
    // another's, so no machine's responses change whose another's were.
    struct Stores {
        const HubStore &hub;
        const UsageReader &usage;
        FitCache &cache;
        const BudgetStore &budgets;
    };
    FleetReports(std::vector<ProviderInfo> providers, const Stores &stores, const ProjectNames &names,
                 const Clock &clock)
        : m_providers(std::move(providers)), m_stores(stores), m_names(names), m_clock(clock) {}

    // Why there is no report.
    enum class Problem : std::uint8_t { None, NoSuchProvider, NoSuchAccount, NoBudgets };
    struct Answer {
        std::optional<Report> report;  // none: see problem
        Problem problem = Problem::None;
        std::set<std::string> known;                   // with a problem: the providers or accounts there are
        std::map<std::string, std::int64_t> machines;  // when each machine last pushed
    };
    // The report of an account, by the name it has in the fleet. Usage that
    // no machine named an account for is in nobody's.
    [[nodiscard]] Answer status(const std::string &provider, const std::string &account) const;

    // A dispatcher's question: may work of this priority start for this
    // project on this account? An empty project is work that is no project's.
    struct BudgetQuestion {
        std::string provider;
        std::string account;
        std::string project;
        Priority priority = Priority::Normal;
        std::string group;  // the model family the work runs on (see DispatchQuery)
    };
    struct BudgetAnswer {
        BudgetQuestion question;
        DispatchDecision decision;  // only without a problem
        Problem problem = Problem::None;
        std::set<std::string> known;  // as in Answer
    };
    // The answer by the project's usage over every machine, under the
    // project it was merged into, if any. A project with no usage yet is held
    // to the default budget and the reserve. The account's readings are
    // fresh as its pool is (see HubService::pools); with none it is stale.
    [[nodiscard]] BudgetAnswer budget(const BudgetQuestion &question) const;

  private:
    [[nodiscard]] Answer build(const std::string &provider, const std::string &account, const Budgets &budgets,
                               const ReportRequest &request) const;
    // Whether the account's pool was read recently enough to go by.
    [[nodiscard]] bool fresh(const std::string &provider, const std::string &account) const;

    std::vector<ProviderInfo> m_providers;
    Stores m_stores;
    const ProjectNames &m_names;
    const Clock &m_clock;
};
