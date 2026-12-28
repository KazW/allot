#pragma once

#include "app/projectnames.h"
#include "domain/budget_store.h"
#include "domain/clock.h"
#include "domain/dispatch.h"
#include "domain/fit_cache.h"
#include "domain/hub_store.h"
#include "domain/pools.h"
#include "domain/report.h"
#include "domain/select.h"
#include "domain/usage_store.h"
#include "domain/window.h"

#include <cstddef>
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
                 const Clock &clock, std::string tokenProvider = {})
        : m_providers(std::move(providers)), m_stores(stores), m_names(names), m_clock(clock),
          m_tokenProvider(std::move(tokenProvider)) {}

    // Why there is no report.
    enum class Problem : std::uint8_t { None, NoSuchProvider, NoSuchAccount, NoBudgets };
    struct Answer {
        std::optional<Report> report;  // none: see problem
        Problem problem = Problem::None;
        std::set<std::string> known;                   // with a problem: the providers or accounts there are
        std::map<std::string, std::int64_t> machines;  // when each machine last pushed
        std::optional<Pool> pool = std::nullopt;       // the account's, when its plan reports no percentages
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
    // An account of the token provider is held by its limit alone.
    [[nodiscard]] BudgetAnswer budget(const BudgetQuestion &question) const;

    // A dispatcher's other question: which of these accounts should work of
    // this priority for this project start on? Each subscription is checked
    // as budget() checks it; one the hub has no report of may start, as
    // stale (fail-open), and overflow always may.
    struct SelectQuestion {
        std::string project;
        Priority priority = Priority::Normal;
        SelectOptions options;
        std::vector<SelectCandidate> candidates;
    };
    struct SelectAnswer {
        std::vector<CandidateState> ranked;  // every candidate, best first
        Selection selection;                 // only without a problem
        Problem problem = Problem::None;     // NoBudgets, or none
    };
    [[nodiscard]] SelectAnswer select(const SelectQuestion &question) const;

  private:
    // The hub's rows as one request reads them (in the .cpp).
    class Snapshot;
    // How much of the projects' history a report has: all of it, for the
    // totals it shows, or what tells which project the request's folders are in,
    // for an answer that only looks at the running windows.
    enum class History : std::uint8_t { All, Related };
    // A budget question's answer, with the report it was decided on.
    struct Decided {
        BudgetAnswer answer;
        std::optional<Report> report;
    };
    [[nodiscard]] Decided decide(Snapshot &snapshot, const BudgetQuestion &question, const Budgets &budgets,
                                 const std::vector<Pool> &pools) const;
    // The status and the decision for an account of the token provider.
    [[nodiscard]] Answer tokenStatus(const std::string &account) const;
    [[nodiscard]] BudgetAnswer decideTokens(const BudgetQuestion &question, const std::vector<Pool> &pools) const;
    [[nodiscard]] CandidateState assess(Snapshot &snapshot, const SelectQuestion &question, std::size_t order,
                                        const Budgets &budgets, const std::vector<Pool> &pools) const;
    [[nodiscard]] Answer build(Snapshot &snapshot, const std::string &provider, const Budgets &budgets,
                               const ReportRequest &request, History history) const;
    // The pools as they are now, fresh as HubService::pools has them.
    [[nodiscard]] std::vector<Pool> currentPools(const Snapshot &snapshot) const;

    std::vector<ProviderInfo> m_providers;
    Stores m_stores;
    const ProjectNames &m_names;
    const Clock &m_clock;
    std::string m_tokenProvider;
};
