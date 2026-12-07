#include "app/weekservice.h"

#include "app/attribution.h"
#include "app/calibration.h"
#include "domain/contract.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>
#include <string>

namespace {
constexpr std::int64_t Day = 24LL * 3600 * 1000;
// Sources disagree about a reset by up to an hour (see Calibration::steps).
constexpr std::int64_t ResetSlack = 2LL * 3600 * 1000;
// With no reading to say when an account's weeks end, they end on Mondays at
// midnight UTC: stable, so stepping back lands on the same weeks every time.
constexpr std::int64_t FirstMonday = 4 * Day;

// The week the query names, never later than this one.
Weeks::Span querySpan(const WeekQuery &query, Weeks::Span thisWeek, std::int64_t phase, std::int64_t length) {
    if (query.week.at == 0)
        return Weeks::shifted(thisWeek, length, query.week.offset);
    // A negative moment is no request: it means the current week, as before.
    return query.week.at > 0 ? Weeks::holding(phase, length, query.week.at) : thisWeek;
}

// Whose usage is wanted: one account's, of one provider.
struct AccountScope {
    AccountScope() = delete;  // an aggregate, filled by brace initialisation (C++17)
    const std::string &provider;
    const std::string &account;
    const Attribution &attribution;
};

// What the week's responses add up to, per project, before scaling. Each
// response is folded in as it passes and none is kept.
struct WeekTally {
    std::map<std::string, WeekProject> projects;
    std::map<std::string, std::map<std::string, double>> units;  // by project, then family, of the ones that count
    Tokens tokens;                                               // all of the week's, whatever counts
};

// Folds the week's responses from this account into a tally and into the
// running totals the week's fit is made from, each under the project it
// counts for now.
class WeekPass : public MessageVisitor {
  public:
    struct Parts {
        const AccountScope &scope;
        const Budgets &budgets;
        const WindowSpec &window;
        Weeks::Span span;
        WeekTally &tally;
        Calibration::Usage &usage;
    };
    explicit WeekPass(const Parts &parts) : m_parts(parts) {}
    void visit(const Message &m) override {
        // A week runs from one reset to the next.
        ALLOT_EXPECT(m_parts.span.start < m_parts.span.end);
        if (m.ts >= m_parts.span.end || !belongs(m_parts.scope, m))
            return;
        const std::string family = m.family.value_or("");
        const std::string project = m_parts.budgets.resolve(m.project);
        WeekTally &t = m_parts.tally;
        WeekProject &p = t.projects[project];
        p.path = project;
        p.tokens += m.tokens;
        p.byModel[m.model.value_or("")] += m.tokens;
        t.tokens += m.tokens;
        if (!m_parts.window.counts(family))
            return;
        const double units = m.tokens.units();
        t.units[project][family] += units;
        m_parts.usage.add(m.ts, family, units);
    }

  private:
    [[nodiscard]] static bool belongs(const AccountScope &scope, const Message &m) {
        return scope.attribution.account(m.session.value_or(""), m.ts) == scope.account;
    }
    Parts m_parts;
};

// The week's readings are the ones of the reset that closed it. The plan's
// level at its end is the highest one: a status line can repeat an older,
// lower header.
std::vector<Reading> weekReadings(const UsageReader &reader, const AccountScope &scope, const WindowSpec &window,
                                  Weeks::Span span) {
    ALLOT_EXPECT(span.start < span.end);
    ALLOT_EXPECT(!window.id.empty());
    std::vector<Reading> readings;
    ReadingQuery wanted;
    wanted.provider = scope.provider;
    wanted.window = window.id;
    wanted.since = span.start;
    const auto rList = reader.readings(wanted);
    readings.reserve(rList.size());
    for (const Reading &r : rList) {
        if (r.resetsAt <= 0 || std::llabs(r.resetsAt - span.end) > ResetSlack)
            continue;
        std::string owner = r.account;
        if (owner.empty() && r.source == Sources::LimitHit)
            owner = scope.attribution.owner(r.resetsAt);
        if (owner.empty())
            owner = scope.attribution.account(r.session, r.ts);
        if (owner == scope.account)
            readings.push_back(r);
    }
    ALLOT_EXPECT(readings.size() <= rList.size());
    return readings;
}

// What the week asks of the responses.
struct WeekAsk {
    WeekAsk() = delete;  // an aggregate, filled by brace initialisation (C++17)
    const AccountScope &scope;
    const Budgets &budgets;
    const WindowSpec &window;
    Weeks::Span span;
};

struct Folded {
    WeekTally tally;
    Calibration::Usage usage;
};

// The week's responses are folded as they pass, into each project's tally and
// the running totals of the fit, and none is held.
Folded foldWeek(const UsageReader &reader, const WeekAsk &ask, const std::vector<Reading> &readings) {
    Folded folded{{}, Calibration::Usage(readings, 1.0, ask.window.length)};
    WeekPass pass({ask.scope, ask.budgets, ask.window, ask.span, folded.tally, folded.usage});
    forEachMessage(reader, ask.scope.provider, ask.span.start, pass);
    folded.usage.finish();
    return folded;
}

// What each project's units cost in the fit's percentage points, unscaled,
// and what they add up to.
struct WeekCost {
    std::map<std::string, double> estimate;
    double local = 0;
};

WeekCost priceTally(const WeekTally &tally, const Fit &fit, const Prices &prices) {
    WeekCost cost;
    for (const auto &[project, byFamily] : tally.units) {
        double pct = 0;
        for (const auto &[family, units] : byFamily)
            pct += fit.percentFor(family, units, prices);
        cost.estimate[project] = pct;
        cost.local += pct;
    }
    // An estimate only for a project that has responses.
    ALLOT_EXPECT(cost.estimate.size() <= tally.projects.size());
    return cost;
}

// Splits the week's percent between this machine's usage and the rest, and
// returns the factor that scales each project's estimate; -1 when the week
// has no reading to scale to.
double splitPercent(WeekReport &report, double local) {
    // A week with no readings has no level, and the split is made once, from nothing.
    ALLOT_EXPECT(report.known || report.percent == -1);
    ALLOT_EXPECT(report.local == 0 && report.elsewhere == 0);
    if (!report.known)
        return -1;
    if (report.calibrated) {
        const double scale = local > report.percent && local > 0 ? report.percent / local : 1;
        report.local = local * scale;
        report.elsewhere = std::max(0.0, report.percent - report.local);
        return scale;
    }
    // Usage no message here accounts for is elsewhere, not local.
    report.local = local > 0 ? report.percent : 0;
    report.elsewhere = local > 0 ? 0 : report.percent;
    return local > 0 ? report.percent / local : 0;
}

// Each project's display name, merges, scaled percent and share of the tokens.
void nameAndScale(WeekTally &tally, const WeekCost &cost, const Budgets &budgets, ProjectNames names, double scale) {
    const std::int64_t totalTokens = tally.tokens.total();
    // Every estimate is of a project listed.
    ALLOT_EXPECT(std::all_of(cost.estimate.cbegin(), cost.estimate.cend(),
                             [&tally](const auto &entry) { return tally.projects.count(entry.first) > 0; }));
    for (auto &[path, project] : tally.projects) {
        ALLOT_EXPECT(project.path == path);
        std::string name = budgets.name(path);
        if (name.empty())
            name = names.displayName(path);
        project.name = name;
        project.merged = budgets.mergedInto(path);
        const auto estimate = cost.estimate.find(path);
        project.percent = scale < 0 ? -1 : (estimate != cost.estimate.end() ? estimate->second : 0.0) * scale;
        project.tokenShare =
            totalTokens > 0 ? 100.0 * static_cast<double>(project.tokens.total()) / static_cast<double>(totalTokens)
                            : 0;
    }
}

void sortProjects(std::vector<WeekProject> &projects) {
    const auto ranked = [](const WeekProject &a, const WeekProject &b) {
        if (a.percent != b.percent)
            return a.percent > b.percent;
        if (a.tokens.total() != b.tokens.total())
            return a.tokens.total() > b.tokens.total();
        return a.path < b.path;
    };
    std::sort(projects.begin(), projects.end(), ranked);
    // The path is the last tie-break, so it tells every two projects apart.
    std::set<std::string> paths;
    std::transform(projects.cbegin(), projects.cend(), std::inserter(paths, paths.end()),
                   [](const WeekProject &p) { return p.path; });
    ALLOT_EXPECT(paths.size() == projects.size());
}

// The account as the provider knows it, or one made of its id.
Account accountNamed(const Accounts &accounts, const std::string &id) {
    Account found = accounts.get(id);
    if (found.id.empty())
        found = {id, id, {}, {}, false};
    return found;
}

// A week with readings is known, and its level is the highest of them.
void readLevel(WeekReport &report, const std::vector<Reading> &readings) {
    report.known = !readings.empty();
    for (const Reading &r : readings)
        report.percent = std::max(report.percent, r.percent);
    // Nothing known is a level of nothing.
    ALLOT_EXPECT(report.known || report.percent == -1);
}
}

WeekReport WeekService::build(const Budgets &budgets, const WeekQuery &query) const {
    WeekReport report;
    report.provider = m_provider.info().id;
    const std::int64_t now = m_clock.now();
    const WindowSpec &window = m_provider.info().primary();
    // A provider declares a primary window with a length.
    ALLOT_EXPECT(window.length > 0);
    report.window = window;
    report.window.primary = true;
    if (window.reset != WindowSpec::Reset::Scheduled) {
        report.error = window.name() + " has no schedule of its own, so it has no weeks to step back through.";
        return report;
    }
    const std::string account = query.account.empty() ? m_provider.accounts().currentAccount() : query.account;
    report.account = accountNamed(m_provider.accounts().accounts(), account);

    const Attribution attribution(m_provider.info(), m_reader, m_provider.plan(), m_provider.accounts());
    const std::int64_t phase = attribution.phase(account) > 0 ? attribution.phase(account) : FirstMonday;
    const Weeks::Span thisWeek = Weeks::holding(phase, window.length, now);
    const Weeks::Span span = querySpan(query, thisWeek, phase, window.length);
    if (span.start >= thisWeek.end) {
        report.error = "That week hasn't happened yet.";
        return report;
    }
    report.start = span.start;
    report.end = span.end;
    report.offset = static_cast<int>((span.end - thisWeek.end) / window.length);
    const std::int64_t first = m_reader.firstMessageAt(m_provider.info().id);
    report.hasEarlier = first > 0 && first < span.start;

    const AccountScope scope{m_provider.info().id, account, attribution};
    const std::vector<Reading> readings = weekReadings(m_reader, scope, window, span);
    readLevel(report, readings);

    Folded folded = foldWeek(m_reader, {scope, budgets, window, span}, readings);
    WeekTally &tally = folded.tally;
    const Calibration::Usage &usage = folded.usage;
    report.tokens = tally.tokens;

    // Each project's cost in percentage points of the plan, from a fit of the
    // week's own steps (or API price ratios until there are enough of them):
    // Anthropic changes the allotment from week to week, so no other week's fit applies.
    const Fit fit = Calibration::fit(window, m_provider.info().prices, readings, usage, 1.0);
    report.calibrated = report.known && fit.calibrated;

    const WeekCost cost = priceTally(tally, fit, m_provider.info().prices);
    const double scale = splitPercent(report, cost.local);
    nameAndScale(tally, cost, budgets, m_names, scale);
    for (const auto &[path, project] : tally.projects)
        report.projects.push_back(project);
    sortProjects(report.projects);
    // A successful report names a week.
    ALLOT_EXPECT(report.error.empty());
    return report;
}
