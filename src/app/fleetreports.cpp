#include "app/fleetreports.h"

#include "app/attribution.h"
#include "app/hubservice.h"
#include "app/reportservice.h"
#include "domain/contract.h"
#include "domain/pools.h"
#include "domain/provider.h"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

namespace {
using Aliases = std::map<std::string, std::string>;

// The hub's rows with every account under its name in the fleet, so what two
// machines call by two names is one account's. The projects' totals are one
// account's too, once addUp has worked them out: there are none before.
class FleetReader : public UsageReader {
  public:
    FleetReader(const UsageReader &rows, const HubStore &hub)
        : m_rows(rows), m_hub(hub), m_aliases(hub.accountAliases()) {}

    [[nodiscard]] std::vector<Message> messages(const std::string &provider, std::int64_t since) const override {
        return m_rows.messages(provider, since);
    }
    [[nodiscard]] std::vector<ProjectTotal> projectTotals(const std::string & /*provider*/) const override {
        return m_totals;
    }
    [[nodiscard]] std::int64_t lastMessageAt(const std::string &provider, const std::string &session) const override {
        return m_rows.lastMessageAt(provider, session);
    }
    [[nodiscard]] std::int64_t firstMessageAt(const std::string &provider) const override {
        return m_rows.firstMessageAt(provider);
    }
    // Asked for the limits that were hit, there are none: they are how a machine
    // works out which account a session went on as, and each pushed its answer.
    // Worked out again here, a session of an account that is out would be nobody's.
    [[nodiscard]] std::vector<Reading> readings(const ReadingQuery &query) const override {
        // A reading is stored under its provider and window.
        ALLOT_EXPECT(!query.provider.empty());
        ALLOT_EXPECT(!query.window.empty());
        if (query.source == Sources::LimitHit)
            return {};
        std::vector<Reading> found = m_rows.readings(query);
        for (Reading &reading : found)
            reading.account = fleetAccount(m_aliases, reading.account);
        return found;
    }
    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series) const override {
        return m_rows.latestReading(series);
    }
    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string &provider) const override {
        std::vector<SessionAccount> found = m_hub.sessionAccounts(provider);
        for (SessionAccount &session : found)
            session.account = fleetAccount(m_aliases, session.account);
        return found;
    }
    // Who sat where is each machine's to know; it pushed the accounts it worked out.
    [[nodiscard]] std::vector<SeatChange> seatChanges(const std::string & /*provider*/) const override { return {}; }

    // Adds up each project's usage by the account, over all the hub has.
    void addUp(const std::string &provider, const Attribution &attribution, const std::string &account) {
        // Nobody's usage is in no account's report.
        ALLOT_EXPECT(!provider.empty() && !account.empty());
        // A reader is one report's, so it adds up one account, once.
        ALLOT_EXPECT(m_totals.empty());
        std::map<std::string, ProjectTotal> totals;
        for (const Message &m : m_rows.messages(provider, 0)) {
            if (attribution.account(m.session.value_or(""), m.ts) != account)
                continue;
            ProjectTotal &total = totals[m.project];
            total.project = m.project;
            total.tokens += m.tokens;
            total.lastActive = std::max(total.lastActive, m.ts);
        }
        m_totals.reserve(totals.size());
        std::transform(totals.cbegin(), totals.cend(), std::back_inserter(m_totals),
                       [](const auto &entry) { return entry.second; });
        // Each project once.
        ALLOT_EXPECT(m_totals.size() == totals.size());
    }

  private:
    const UsageReader &m_rows;
    const HubStore &m_hub;
    Aliases m_aliases;
    std::vector<ProjectTotal> m_totals;
};

// The accounts the machines named. The primary one, which usage with no known
// account falls to, is nobody's: the hub doesn't guess whose it was.
class FleetAccounts : public AccountSource {
  public:
    explicit FleetAccounts(const std::set<std::string> &names) {
        m_accounts.reserve(names.size() + 1);
        m_accounts.push_back({"", "", "", "", true});
        std::transform(names.cbegin(), names.cend(), std::back_inserter(m_accounts),
                       [](const std::string &name) { return Account{name, name, "", "", false}; });
        // Nobody, and every account once.
        ALLOT_EXPECT(m_accounts.size() == names.size() + 1);
        ALLOT_EXPECT(names.count("") == 0);
    }
    [[nodiscard]] Accounts accounts() const override { return {m_accounts, ""}; }
    [[nodiscard]] std::string currentAccount() const override { return {}; }
    [[nodiscard]] std::string commandLineAccount() const override { return {}; }
    [[nodiscard]] std::map<std::string, std::vector<SessionSpan>> sessionSpans() const override { return {}; }
    [[nodiscard]] std::int64_t primaryParkedAt() const override { return 0; }

  private:
    std::vector<Account> m_accounts;
};

// The hub polls no plan: every reading it has was pushed.
class NoPlanSource : public PlanSource {
  public:
    [[nodiscard]] std::vector<Reading> readings(const std::string & /*primary*/) const override { return {}; }
    [[nodiscard]] std::int64_t changedAt() const override { return 0; }
    [[nodiscard]] std::map<std::string, std::int64_t> scheduleResets() const override { return {}; }
};

class FleetPlan : public MeteredPlan {
  public:
    FleetPlan(const ProviderInfo &info, const std::set<std::string> &accounts) : m_info(info), m_accounts(accounts) {}
    [[nodiscard]] const ProviderInfo &info() const override { return m_info; }
    [[nodiscard]] const AccountSource &accounts() const override { return m_accounts; }
    [[nodiscard]] const PlanSource &plan() const override { return m_plan; }

  private:
    const ProviderInfo &m_info;
    FleetAccounts m_accounts;
    NoPlanSource m_plan;
};

// Every account of the provider that a machine named, by its fleet name.
std::set<std::string> accountsOf(const std::string &provider, const FleetReader &reader, const HubStore &hub) {
    ALLOT_EXPECT(!provider.empty());
    std::set<std::string> names;
    const std::vector<SessionAccount> sessions = reader.sessionAccounts(provider);
    std::transform(sessions.cbegin(), sessions.cend(), std::inserter(names, names.end()),
                   [](const SessionAccount &session) { return session.account; });
    const Aliases aliases = hub.accountAliases();
    for (const Reading &reading : hub.latestReadings())
        if (reading.provider == provider)
            names.insert(fleetAccount(aliases, reading.account));
    names.erase("");
    return names;
}
}  // namespace

namespace {
[[nodiscard]] const Pool *poolOf(const std::vector<Pool> &pools, const std::string &provider,
                                 const std::string &account) {
    const auto found = std::find_if(pools.cbegin(), pools.cend(), [&provider, &account](const Pool &pool) {
        return pool.provider == provider && pool.account == account;
    });
    return found != pools.cend() ? &*found : nullptr;
}

// The accounts of a provider that have a pool.
[[nodiscard]] std::set<std::string> pooledAccounts(const std::vector<Pool> &pools, const std::string &provider) {
    ALLOT_EXPECT(!provider.empty());
    std::set<std::string> names;
    for (const Pool &pool : pools)
        if (pool.provider == provider)
            names.insert(pool.account);
    ALLOT_EXPECT(names.size() <= pools.size());
    return names;
}
}  // namespace

// Its usage is counted for all time and in its pool, never against a budget.
FleetReports::Answer FleetReports::tokenStatus(const std::string &account) const {
    ALLOT_EXPECT(!m_tokenProvider.empty());
    Answer answer;
    answer.machines = m_stores.hub.machines();
    const std::vector<Pool> pools = currentPools();
    if (const Pool *pool = poolOf(pools, m_tokenProvider, account))
        answer.pool = *pool;
    auto reports = tokenReports(m_stores.usage, m_tokenProvider, m_clock, m_stores.hub.accountAliases());
    if (const auto found = reports.find(account); found != reports.end()) {
        answer.report = std::move(found->second);
    } else if (answer.pool) {
        // It hit its limit before anything was answered.
        Report report;
        report.provider = m_tokenProvider;
        report.now = m_clock.now();
        report.account = {account, account, "", "", false};
        answer.report = std::move(report);
    } else {
        answer.problem = Problem::NoSuchAccount;
        answer.known = pooledAccounts(pools, m_tokenProvider);
        for (const auto &entry : reports)
            answer.known.insert(entry.first);
    }
    ALLOT_EXPECT(answer.report.has_value() == (answer.problem == Problem::None));
    return answer;
}

FleetReports::Answer FleetReports::status(const std::string &provider, const std::string &account) const {
    if (!provider.empty() && provider == m_tokenProvider)
        return tokenStatus(account);
    Budgets budgets;
    if (!m_stores.budgets.load(budgets).ok()) {
        Answer answer;
        answer.problem = Problem::NoBudgets;
        answer.machines = m_stores.hub.machines();
        return answer;
    }
    ReportRequest request;
    request.account = account;
    Answer answer = build(provider, account, budgets, request);
    // A report, or why there is none.
    ALLOT_EXPECT(answer.report.has_value() == (answer.problem == Problem::None));
    return answer;
}

FleetReports::Answer FleetReports::build(const std::string &provider, const std::string &account,
                                         const Budgets &budgets, const ReportRequest &request) const {
    Answer answer;
    answer.machines = m_stores.hub.machines();
    const auto info = std::find_if(m_providers.cbegin(), m_providers.cend(),
                                   [&provider](const ProviderInfo &each) { return each.id == provider; });
    if (info == m_providers.cend()) {
        answer.problem = Problem::NoSuchProvider;
        std::transform(m_providers.cbegin(), m_providers.cend(), std::inserter(answer.known, answer.known.end()),
                       [](const ProviderInfo &each) { return each.id; });
        return answer;
    }
    FleetReader reader(m_stores.usage, m_stores.hub);
    const std::set<std::string> accounts = accountsOf(provider, reader, m_stores.hub);
    if (accounts.count(account) == 0) {
        answer.problem = Problem::NoSuchAccount;
        answer.known = accounts;
        return answer;
    }
    const FleetPlan plan(*info, accounts);
    reader.addUp(provider, Attribution(*info, reader, plan.plan(), plan.accounts()), account);
    answer.report = ReportService(plan, reader, m_stores.cache, m_names, m_clock).build(budgets, request);
    // The report is the one asked for.
    ALLOT_EXPECT(answer.report->account.id == account);
    ALLOT_EXPECT(answer.report->provider == provider && answer.problem == Problem::None);
    return answer;
}

std::vector<Pool> FleetReports::currentPools() const {
    // Read once: the setting can change between two reads.
    const std::int64_t configured = m_stores.hub.freshFor();
    const std::int64_t freshFor = configured > 0 ? configured : HubService::FreshFor;
    // Fresh for some time, as HubService::pools has it.
    ALLOT_EXPECT(freshFor > 0);
    return fleetPools(m_stores.hub, m_providers, m_tokenProvider, m_clock.now(), freshFor);
}

FleetReports::BudgetAnswer FleetReports::budget(const BudgetQuestion &question) const {
    Budgets budgets;
    if (!m_stores.budgets.load(budgets).ok()) {
        BudgetAnswer answer;
        answer.question = question;
        answer.problem = Problem::NoBudgets;
        return answer;
    }
    BudgetAnswer answer = decide(question, budgets, currentPools()).answer;
    // The answer is to the question, with the budgets read.
    ALLOT_EXPECT(answer.question.priority == question.priority);
    ALLOT_EXPECT(answer.problem != Problem::NoBudgets);
    return answer;
}

FleetReports::BudgetAnswer FleetReports::decideTokens(const BudgetQuestion &question,
                                                      const std::vector<Pool> &pools) const {
    ALLOT_EXPECT(question.provider == m_tokenProvider);
    BudgetAnswer answer;
    answer.question = question;
    if (const Pool *pool = poolOf(pools, question.provider, question.account)) {
        answer.decision = decideByLimit(pool->limited, pool->retryAt, question.priority);
        // Nothing starts on a limited account.
        ALLOT_EXPECT(answer.decision.allow != pool->limited);
        return answer;
    }
    answer.problem = Problem::NoSuchAccount;
    answer.known = pooledAccounts(pools, question.provider);
    return answer;
}

FleetReports::Decided FleetReports::decide(const BudgetQuestion &question, const Budgets &budgets,
                                           const std::vector<Pool> &pools) const {
    Decided decided;
    if (!m_tokenProvider.empty() && question.provider == m_tokenProvider) {
        decided.answer = decideTokens(question, pools);
        return decided;
    }
    BudgetAnswer &answer = decided.answer;
    answer.question = question;
    // A merged project's usage and budget are the project it ended up in.
    const std::string project = question.project.empty() ? std::string() : budgets.resolve(question.project);
    ReportRequest request;
    request.account = question.account;
    // A project merged into another is still a project.
    ALLOT_EXPECT(project.empty() == question.project.empty());
    if (!project.empty())
        request.directories = {project};
    Answer built = build(question.provider, question.account, budgets, request);
    answer.problem = built.problem;
    answer.known = built.known;
    if (!built.report)
        return decided;
    const std::vector<ProjectUsage> &projects = built.report->projects;
    const auto row = std::find_if(projects.cbegin(), projects.cend(),
                                  [&project](const ProjectUsage &each) { return each.path == project; });
    // A project inside another (a path under its path) is that one's.
    const ProjectUsage *usage =
        project.empty() ? nullptr : (row != projects.cend() ? &*row : built.report->find(project));
    const Pool *pool = poolOf(pools, question.provider, question.account);
    answer.decision =
        decideDispatch(*built.report, usage, {question.priority, question.group, pool != nullptr && pool->fresh});
    decided.report = std::move(built.report);
    // The decision is for the question asked.
    ALLOT_EXPECT(answer.decision.priority == question.priority);
    ALLOT_EXPECT(answer.problem == Problem::None);
    return decided;
}

CandidateState FleetReports::assess(const SelectQuestion &question, std::size_t order, const Budgets &budgets,
                                    const std::vector<Pool> &pools) const {
    // A candidate of the question.
    ALLOT_EXPECT(order < question.candidates.size());
    const SelectCandidate &candidate = question.candidates[order];
    if (candidate.tier == CandidateTier::Overflow)
        return overflowCandidate(candidate, order, question.priority);
    const Decided decided = decide(
        {candidate.provider, candidate.account, question.project, question.priority, candidate.group}, budgets, pools);
    if (decided.answer.decision.limited)
        return knownCandidate(candidate, order, decided.answer.decision, {});
    if (!decided.report)
        return unknownCandidate(candidate, order, question.priority);
    const Pool *pool = poolOf(pools, candidate.provider, candidate.account);
    return knownCandidate(candidate, order, decided.answer.decision,
                          candidateWindows(*decided.report, candidate.group, pool));
}

FleetReports::SelectAnswer FleetReports::select(const SelectQuestion &question) const {
    // A choice is among some candidates.
    ALLOT_EXPECT(!question.candidates.empty());
    SelectAnswer answer;
    Budgets budgets;
    if (!m_stores.budgets.load(budgets).ok()) {
        answer.problem = Problem::NoBudgets;
        return answer;
    }
    const std::vector<Pool> now = currentPools();
    std::vector<CandidateState> states;
    states.reserve(question.candidates.size());
    for (std::size_t i = 0; i < question.candidates.size(); ++i)
        states.push_back(assess(question, i, budgets, now));
    answer.ranked = rankCandidates(std::move(states), question.options);
    answer.selection = summarizeSelection(answer.ranked);
    // Every candidate, ranked.
    ALLOT_EXPECT(answer.ranked.size() == question.candidates.size());
    return answer;
}
