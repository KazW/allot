#include "app/weekservice.h"

#include "app/attribution.h"
#include "app/calibration.h"
#include "domain/contract.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <set>
#include <string>

namespace {
constexpr std::int64_t Day = 24LL * 3600 * 1000;
// Sources disagree about a reset by up to an hour (see Calibration::steps).
constexpr std::int64_t ResetSlack = 2LL * 3600 * 1000;
// With no reading to say when an account's weeks end, they end on Mondays at
// midnight UTC: stable, so stepping back lands on the same weeks every time.
constexpr std::int64_t FirstMonday = 4 * Day;

struct Row {
    std::string project, family, model;
    Tokens tokens;
    double units = 0;
    std::int64_t ts = 0;
};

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

// The week's responses from this account, each under the project it counts for now.
std::vector<Row> weekRows(const UsageReader &reader, const AccountScope &scope, Weeks::Span span,
                          const Budgets &budgets) {
    // A week runs from one reset to the next.
    ALLOT_EXPECT(span.start < span.end);
    std::vector<Row> rows;
    const auto messages = reader.messages(scope.provider, span.start);
    rows.reserve(messages.size());
    for (const Message &m : messages) {
        if (m.ts >= span.end || scope.attribution.account(m.session.value_or(""), m.ts) != scope.account)
            continue;
        rows.push_back({budgets.resolve(m.project), m.family.value_or(""), m.model.value_or(""), m.tokens,
                        m.tokens.units(), m.ts});
    }
    // Rows are only left out, and every one falls in the week.
    ALLOT_EXPECT(rows.size() <= messages.size());
    ALLOT_EXPECT(std::all_of(rows.cbegin(), rows.cend(),
                             [&span](const Row &r) { return r.ts >= span.start && r.ts < span.end; }));
    return rows;
}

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

// The responses that count against the window, as samples for the fit.
std::vector<Sample> countedSamples(const std::vector<Row> &rows, const WindowSpec &window) {
    std::vector<Sample> samples;
    for (const Row &r : rows)
        if (window.counts(r.family))
            samples.push_back({r.ts, r.family, r.units});
    return samples;
}

// What the week's responses add up to, per project, before scaling.
struct WeekTally {
    std::map<std::string, WeekProject> projects;
    std::map<std::string, double> estimate;  // each project's percentage points, unscaled
    double local = 0;
};

WeekTally tallyRows(WeekReport &report, const std::vector<Row> &rows, const WindowSpec &window, const Fit &fit,
                    const Prices &prices) {
    // Tallied once, before any project is added to the report.
    ALLOT_EXPECT(report.projects.empty());
    WeekTally t;
    for (const Row &r : rows) {
        WeekProject &p = t.projects[r.project];
        p.path = r.project;
        p.tokens += r.tokens;
        p.byModel[r.model] += r.tokens;
        report.tokens += r.tokens;
        if (!window.counts(r.family))
            continue;
        const double pct = fit.percentFor(r.family, r.units, prices);
        t.estimate[r.project] += pct;
        t.local += pct;
    }
    // A project for every distinct one of the rows, and an estimate only for those.
    ALLOT_EXPECT(t.projects.size() <= rows.size());
    ALLOT_EXPECT(t.estimate.size() <= t.projects.size());
    return t;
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
void nameAndScale(WeekTally &tally, const Budgets &budgets, ProjectNames names, double scale,
                  std::int64_t totalTokens) {
    // Every estimate is of a project listed.
    ALLOT_EXPECT(std::all_of(tally.estimate.cbegin(), tally.estimate.cend(),
                             [&tally](const auto &entry) { return tally.projects.count(entry.first) > 0; }));
    for (auto &[path, project] : tally.projects) {
        ALLOT_EXPECT(project.path == path);
        std::string name = budgets.name(path);
        if (name.empty())
            name = names.displayName(path);
        project.name = name;
        project.merged = budgets.mergedInto(path);
        const auto estimate = tally.estimate.find(path);
        project.percent = scale < 0 ? -1 : (estimate != tally.estimate.end() ? estimate->second : 0.0) * scale;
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
}

WeekReport WeekService::build(const Budgets &budgets, const WeekQuery &query) const {
    WeekReport report;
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
    const Accounts accounts = m_provider.accounts().accounts();
    report.account = accounts.get(account);
    if (report.account.id.empty())
        report.account = {account, account, {}, {}, false};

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
    const std::vector<Row> rows = weekRows(m_reader, scope, span, budgets);
    const std::vector<Reading> readings = weekReadings(m_reader, scope, window, span);
    report.known = !readings.empty();
    for (const Reading &r : readings)
        report.percent = std::max(report.percent, r.percent);

    // Each project's cost in percentage points of the plan, from a fit of the
    // week's own steps (or API price ratios until there are enough of them):
    // Anthropic changes the allotment from week to week, so no other week's fit applies.
    const Fit fit = Calibration::fit(window, m_provider.info().prices, readings, countedSamples(rows, window), 1.0);
    report.calibrated = report.known && fit.calibrated;

    WeekTally tally = tallyRows(report, rows, window, fit, m_provider.info().prices);
    const double scale = splitPercent(report, tally.local);
    nameAndScale(tally, budgets, m_names, scale, report.tokens.total());
    for (const auto &[path, project] : tally.projects)
        report.projects.push_back(project);
    sortProjects(report.projects);
    // A successful report names a week.
    ALLOT_EXPECT(report.error.empty());
    ALLOT_EXPECT(report.start < report.end);
    return report;
}
