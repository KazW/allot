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
#include <tuple>
#include <utility>

namespace {
using Aliases = std::map<std::string, std::string>;

// The hub's rows of one provider with every account under its name in the
// fleet, so what two machines call by two names is one account's. It answers
// one request, whose candidates share it: what they all need is read once.
// The projects' totals are one account's too, once addUp or addRelated has
// worked them out: there are none before.
class FleetReader : public UsageReader {
  public:
    FleetReader(const UsageReader &rows, std::vector<SessionAccount> sessions, const Aliases &aliases)
        : m_rows(rows), m_aliases(aliases), m_sessions(std::move(sessions)) {
        for (SessionAccount &session : m_sessions)
            session.account = fleetAccount(m_aliases, session.account);
    }

    [[nodiscard]] std::vector<Message> messages(const std::string &provider, std::int64_t since) const override {
        if (!m_from || since < *m_from) {
            m_messages = m_rows.messages(provider, since);
            m_from = since;
        }
        const auto first = std::lower_bound(m_messages.cbegin(), m_messages.cend(), since,
                                            [](const Message &m, std::int64_t ts) { return m.ts < ts; });
        // Oldest first, so what is asked for is the end of what was read.
        ALLOT_EXPECT(first == m_messages.cend() || first->ts >= since);
        ALLOT_EXPECT(first == m_messages.cbegin() || std::prev(first)->ts < since);
        return {first, m_messages.cend()};
    }
    [[nodiscard]] std::vector<Message> messagesOf(const std::string &provider,
                                                  const std::set<std::string> &projects) const override {
        const auto found = m_related.find(projects);
        return found != m_related.end()
                   ? found->second
                   : m_related.emplace(projects, m_rows.messagesOf(provider, projects)).first->second;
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
        const auto key = std::make_tuple(query.window, query.since, query.newest);
        // A report asks for a window's readings in two ways only, told apart by `newest`.
        ALLOT_EXPECT(query.source.empty() && query.atLeast < 0);
        ALLOT_EXPECT(query.withAccount == query.newest && query.withReset == query.newest);
        const auto known = m_readings.find(key);
        if (known != m_readings.end())
            return known->second;
        std::vector<Reading> found = m_rows.readings(query);
        for (Reading &reading : found)
            reading.account = fleetAccount(m_aliases, reading.account);
        return m_readings.emplace(key, std::move(found)).first->second;
    }
    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series) const override {
        return m_rows.latestReading(series);
    }
    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string & /*provider*/) const override {
        return m_sessions;
    }
    [[nodiscard]] const std::vector<SessionAccount> &sessions() const { return m_sessions; }
    // Who sat where is each machine's to know; it pushed the accounts it worked out.
    [[nodiscard]] std::vector<SeatChange> seatChanges(const std::string & /*provider*/) const override { return {}; }

    // Adds up each project's usage by the account, over all the hub has.
    void addUp(const std::string &provider, const Attribution &attribution, const std::string &account) {
        totalOf(messages(provider, 0), attribution, account);
    }
    // The same of these projects alone, for an answer that needs no others.
    void addRelated(const std::string &provider, const std::set<std::string> &projects, const Attribution &attribution,
                    const std::string &account) {
        ALLOT_EXPECT(!projects.empty());
        totalOf(messagesOf(provider, projects), attribution, account);
        ALLOT_EXPECT(m_totals.size() <= projects.size());
    }
    // Forgets another account's totals.
    void clearTotals() { m_totals.clear(); }

  private:
    void totalOf(const std::vector<Message> &responses, const Attribution &attribution, const std::string &account) {
        // Nobody's usage is in no account's report.
        ALLOT_EXPECT(!account.empty());
        // Another account's totals are never added to.
        ALLOT_EXPECT(m_totals.empty());
        std::map<std::string, ProjectTotal> totals;
        for (const Message &m : responses) {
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

    const UsageReader &m_rows;
    const Aliases &m_aliases;
    std::vector<SessionAccount> m_sessions;
    std::vector<ProjectTotal> m_totals;
    // What was read so far.
    mutable std::optional<std::int64_t> m_from;  // since when m_messages has every response
    mutable std::vector<Message> m_messages;
    mutable std::map<std::set<std::string>, std::vector<Message>> m_related;
    mutable std::map<std::tuple<std::string, std::int64_t, bool>, std::vector<Reading>> m_readings;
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

// The paths whose history can say which project a folder's work is: those it
// is in, and its own when it is in a project already. None when no project
// can cover it, as its own usage of before then changes nothing.
std::set<std::string> relatedPaths(const FleetReader &reader, const std::string &provider, const Budgets &budgets,
                                   const std::string &project) {
    ALLOT_EXPECT(!project.empty());
    std::set<std::string> above = pathsAbove(project);
    above.erase(project);
    const auto covers = [&above](const auto &entry) { return above.count(entry.first) > 0; };
    const bool known = std::any_of(budgets.merges().cbegin(), budgets.merges().cend(), covers)
                       || std::any_of(budgets.merges().cbegin(), budgets.merges().cend(),
                                      [&above](const auto &entry) { return above.count(entry.second) > 0; })
                       || std::any_of(budgets.names().cbegin(), budgets.names().cend(), covers)
                       || std::any_of(budgets.all().cbegin(), budgets.all().cend(), covers);
    if (above.empty() || (!known && reader.messagesOf(provider, above).empty()))
        return {};
    above.insert(project);
    ALLOT_EXPECT(above.size() > 1);
    return above;
}
}  // namespace

// What the hub's rows say as one request is answered, each read at most once
// however many accounts it asks about.
class FleetReports::Snapshot {
  public:
    Snapshot(const Stores &stores, std::int64_t now)
        : m_stores(stores), m_now(now), m_aliases(stores.hub.accountAliases()), m_latest(stores.hub.latestReadings()) {
        // Asked at some time.
        ALLOT_EXPECT(m_now > 0);
    }
    [[nodiscard]] const Aliases &aliases() const { return m_aliases; }
    [[nodiscard]] PoolBasis basis(std::int64_t freshFor) const {
        ALLOT_EXPECT(freshFor > 0);
        return {m_aliases, m_latest, m_now, freshFor};
    }
    [[nodiscard]] FleetReader &reader(const std::string &provider) {
        ALLOT_EXPECT(!provider.empty());
        const auto known = m_readers.find(provider);
        if (known != m_readers.end())
            return known->second;
        return m_readers.try_emplace(provider, m_stores.usage, m_stores.hub.sessionAccounts(provider), m_aliases)
            .first->second;
    }
    // Every account of the provider that a machine named, by its fleet name.
    [[nodiscard]] std::set<std::string> accounts(const std::string &provider) {
        ALLOT_EXPECT(!provider.empty());
        std::set<std::string> names;
        const std::vector<SessionAccount> &sessions = reader(provider).sessions();
        std::transform(sessions.cbegin(), sessions.cend(), std::inserter(names, names.end()),
                       [](const SessionAccount &session) { return session.account; });
        for (const Reading &reading : m_latest)
            if (reading.provider == provider)
                names.insert(fleetAccount(m_aliases, reading.account));
        names.erase("");
        return names;
    }

  private:
    const Stores &m_stores;
    std::int64_t m_now;
    Aliases m_aliases;
    std::vector<Reading> m_latest;
    std::map<std::string, FleetReader> m_readers;
};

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
    const Snapshot snapshot(m_stores, m_clock.now());
    const std::vector<Pool> pools = currentPools(snapshot);
    if (const Pool *pool = poolOf(pools, m_tokenProvider, account))
        answer.pool = *pool;
    auto reports = tokenReports(m_stores.usage, m_tokenProvider, m_clock, snapshot.aliases());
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
    Snapshot snapshot(m_stores, m_clock.now());
    Answer answer = build(snapshot, provider, budgets, request, History::All);
    answer.machines = m_stores.hub.machines();
    // A report, or why there is none.
    ALLOT_EXPECT(answer.report.has_value() == (answer.problem == Problem::None));
    return answer;
}

FleetReports::Answer FleetReports::build(Snapshot &snapshot, const std::string &provider, const Budgets &budgets,
                                         const ReportRequest &request, History history) const {
    Answer answer;
    const std::string &account = request.account;
    const auto info = std::find_if(m_providers.cbegin(), m_providers.cend(),
                                   [&provider](const ProviderInfo &each) { return each.id == provider; });
    if (info == m_providers.cend()) {
        answer.problem = Problem::NoSuchProvider;
        std::transform(m_providers.cbegin(), m_providers.cend(), std::inserter(answer.known, answer.known.end()),
                       [](const ProviderInfo &each) { return each.id; });
        return answer;
    }
    const std::set<std::string> accounts = snapshot.accounts(provider);
    if (accounts.count(account) == 0) {
        answer.problem = Problem::NoSuchAccount;
        answer.known = accounts;
        return answer;
    }
    const FleetPlan plan(*info, accounts);
    FleetReader &reader = snapshot.reader(provider);
    reader.clearTotals();
    if (history == History::All) {
        reader.addUp(provider, Attribution(*info, reader, plan.plan(), plan.accounts()), account);
    } else {
        std::set<std::string> related;
        for (const std::string &directory : request.directories)
            related.merge(relatedPaths(reader, provider, budgets, directory));
        if (!related.empty())
            reader.addRelated(provider, related, Attribution(*info, reader, plan.plan(), plan.accounts()), account);
    }
    answer.report = ReportService(plan, reader, m_stores.cache, m_names, m_clock).build(budgets, request);
    // The report is the one asked for.
    ALLOT_EXPECT(answer.report->account.id == account);
    ALLOT_EXPECT(answer.report->provider == provider && answer.problem == Problem::None);
    return answer;
}

std::vector<Pool> FleetReports::currentPools(const Snapshot &snapshot) const {
    // Read once: the setting can change between two reads.
    const std::int64_t configured = m_stores.hub.freshFor();
    const std::int64_t freshFor = configured > 0 ? configured : HubService::FreshFor;
    // Fresh for some time, as HubService::pools has it.
    ALLOT_EXPECT(freshFor > 0);
    return fleetPools(m_stores.hub, m_providers, m_tokenProvider, snapshot.basis(freshFor));
}

FleetReports::BudgetAnswer FleetReports::budget(const BudgetQuestion &question) const {
    Budgets budgets;
    if (!m_stores.budgets.load(budgets).ok()) {
        BudgetAnswer answer;
        answer.question = question;
        answer.problem = Problem::NoBudgets;
        return answer;
    }
    Snapshot snapshot(m_stores, m_clock.now());
    const std::vector<Pool> pools = currentPools(snapshot);
    BudgetAnswer answer = decide(snapshot, question, budgets, pools).answer;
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

FleetReports::Decided FleetReports::decide(Snapshot &snapshot, const BudgetQuestion &question, const Budgets &budgets,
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
    Answer built = build(snapshot, question.provider, budgets, request, History::Related);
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

CandidateState FleetReports::assess(Snapshot &snapshot, const SelectQuestion &question, std::size_t order,
                                    const Budgets &budgets, const std::vector<Pool> &pools) const {
    // A candidate of the question.
    ALLOT_EXPECT(order < question.candidates.size());
    const SelectCandidate &candidate = question.candidates[order];
    if (candidate.tier == CandidateTier::Overflow)
        return overflowCandidate(candidate, order, question.priority);
    const Decided decided =
        decide(snapshot, {candidate.provider, candidate.account, question.project, question.priority, candidate.group},
               budgets, pools);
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
    Snapshot snapshot(m_stores, m_clock.now());
    const std::vector<Pool> now = currentPools(snapshot);
    std::vector<CandidateState> states;
    states.reserve(question.candidates.size());
    for (std::size_t i = 0; i < question.candidates.size(); ++i)
        states.push_back(assess(snapshot, question, i, budgets, now));
    answer.ranked = rankCandidates(std::move(states), question.options);
    answer.selection = summarizeSelection(answer.ranked);
    // Every candidate, ranked.
    ALLOT_EXPECT(answer.ranked.size() == question.candidates.size());
    return answer;
}
