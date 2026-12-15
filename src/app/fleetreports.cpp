#include "app/fleetreports.h"

#include "app/reportservice.h"
#include "domain/contract.h"
#include "domain/pools.h"
#include "domain/provider.h"

#include <algorithm>
#include <iterator>
#include <set>

namespace {
using Aliases = std::map<std::string, std::string>;

// The hub's rows with every account under its name in the fleet, so what two
// machines call by two names is one account's.
class FleetReader : public UsageReader {
  public:
    FleetReader(const UsageReader &rows, Aliases aliases) : m_rows(rows), m_aliases(std::move(aliases)) {}

    [[nodiscard]] std::vector<Message> messages(const std::string &provider, std::int64_t since) const override {
        return m_rows.messages(provider, since);
    }
    [[nodiscard]] std::vector<ProjectTotal> projectTotals(const std::string &provider) const override {
        return m_rows.projectTotals(provider);
    }
    [[nodiscard]] std::int64_t lastMessageAt(const std::string &provider, const std::string &session) const override {
        return m_rows.lastMessageAt(provider, session);
    }
    [[nodiscard]] std::int64_t firstMessageAt(const std::string &provider) const override {
        return m_rows.firstMessageAt(provider);
    }
    [[nodiscard]] std::vector<Reading> readings(const ReadingQuery &query) const override {
        std::vector<Reading> found = m_rows.readings(query);
        for (Reading &reading : found)
            reading.account = fleetAccount(m_aliases, reading.account);
        return found;
    }
    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series) const override {
        return m_rows.latestReading(series);
    }
    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string &provider) const override {
        std::vector<SessionAccount> found = m_rows.sessionAccounts(provider);
        for (SessionAccount &session : found)
            session.account = fleetAccount(m_aliases, session.account);
        return found;
    }
    // Who sat where is each machine's to know; it pushed the accounts it worked out.
    [[nodiscard]] std::vector<SeatChange> seatChanges(const std::string & /*provider*/) const override { return {}; }

  private:
    const UsageReader &m_rows;
    Aliases m_aliases;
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
    ALLOT_EXPECT(names.count("") == 0);
    return names;
}

// "a, b", or "none".
std::string listed(const std::set<std::string> &names) {
    std::string list;
    for (const std::string &name : names)
        list += (list.empty() ? "" : ", ") + name;
    return list.empty() ? "none" : list;
}
}  // namespace

FleetReports::Answer FleetReports::status(const std::string &provider, const std::string &account) const {
    Answer answer;
    answer.machines = m_stores.hub.machines();
    const auto info = std::find_if(m_providers.cbegin(), m_providers.cend(),
                                   [&provider](const ProviderInfo &each) { return each.id == provider; });
    if (info == m_providers.cend()) {
        std::set<std::string> ids;
        std::transform(m_providers.cbegin(), m_providers.cend(), std::inserter(ids, ids.end()),
                       [](const ProviderInfo &each) { return each.id; });
        answer.problem = "No such provider; there are: " + listed(ids);
        return answer;
    }
    const FleetReader reader(m_stores.usage, m_stores.hub.accountAliases());
    const std::set<std::string> accounts = accountsOf(provider, reader, m_stores.hub);
    if (accounts.count(account) == 0) {
        answer.problem = "No such account of " + provider + "; there are: " + listed(accounts);
        return answer;
    }
    const FleetPlan plan(*info, accounts);
    ReportRequest request;
    request.account = account;
    // The hub has no budgets of its own yet, so this says what was used and not what may be.
    answer.report = ReportService(plan, reader, m_stores.cache, m_names, m_clock).build(Budgets(), request);
    // The report is the one asked for.
    ALLOT_EXPECT(answer.report->account.id == account);
    ALLOT_EXPECT(answer.report->provider == provider && answer.problem.empty());
    return answer;
}
