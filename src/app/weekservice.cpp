#include "app/weekservice.h"

#include "app/attribution.h"
#include "app/calibration.h"
#include "qtstd.h"

#include <QHash>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {
constexpr std::int64_t Day = 24LL * 3600 * 1000;
// Sources disagree about a reset by up to an hour (see Calibration::steps).
constexpr std::int64_t ResetSlack = 2LL * 3600 * 1000;
// With no reading to say when an account's weeks end, they end on Mondays at
// midnight UTC: stable, so stepping back lands on the same weeks every time.
constexpr std::int64_t FirstMonday = 4 * Day;

struct Row {
    QString project, family, model;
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
    const QString &provider;
    const QString &account;
    const Attribution &attribution;
};

// The week's responses from this account, each under the project it counts for now.
QVector<Row> weekRows(const UsageReader &reader, const AccountScope &scope, Weeks::Span span, const Budgets &budgets) {
    QVector<Row> rows;
    for (const Message &m : reader.messages(toStd(scope.provider), span.start)) {
        if (m.ts >= span.end || scope.attribution.account(toQt(m.session), m.ts) != scope.account)
            continue;
        rows.append(
            {budgets.resolve(toQt(m.project)), toQt(m.family), toQt(m.model), m.tokens, m.tokens.units(), m.ts});
    }
    return rows;
}

// The week's readings are the ones of the reset that closed it. The plan's
// level at its end is the highest one: a status line can repeat an older,
// lower header.
QVector<Reading> weekReadings(const UsageReader &reader, const AccountScope &scope, const WindowSpec &window,
                              Weeks::Span span) {
    QVector<Reading> readings;
    ReadingQuery wanted;
    wanted.provider = toStd(scope.provider);
    wanted.window = window.id;
    wanted.since = span.start;
    const auto rList = reader.readings(wanted);
    for (const Reading &r : rList) {
        if (r.resetsAt <= 0 || std::llabs(r.resetsAt - span.end) > ResetSlack)
            continue;
        QString owner = toQt(r.account);
        if (owner.isEmpty() && r.source == Sources::LimitHit)
            owner = scope.attribution.owner(r.resetsAt);
        if (owner.isEmpty())
            owner = scope.attribution.account(toQt(r.session), r.ts);
        if (owner == scope.account)
            readings.append(r);
    }
    return readings;
}

// The responses that count against the window, as samples for the fit.
QVector<Sample> countedSamples(const QVector<Row> &rows, const WindowSpec &window) {
    QVector<Sample> samples;
    for (const Row &r : rows)
        if (window.counts(toStd(r.family)))
            samples.append({r.ts, toStd(r.family), r.units});
    return samples;
}

// What the week's responses add up to, per project, before scaling.
struct WeekTally {
    QHash<QString, WeekProject> projects;
    QHash<QString, double> estimate;  // each project's percentage points, unscaled
    double local = 0;
};

WeekTally tallyRows(WeekReport &report, const QVector<Row> &rows, const WindowSpec &window, const Fit &fit,
                    const Prices &prices) {
    WeekTally t;
    for (const Row &r : rows) {
        WeekProject &p = t.projects[r.project];
        p.path = toStd(r.project);
        p.tokens += r.tokens;
        p.byModel[toStd(r.model)] += r.tokens;
        report.tokens += r.tokens;
        if (!window.counts(toStd(r.family)))
            continue;
        const double pct = fit.percentFor(toStd(r.family), r.units, prices);
        t.estimate[r.project] += pct;
        t.local += pct;
    }
    return t;
}

// Splits the week's percent between this machine's usage and the rest, and
// returns the factor that scales each project's estimate; -1 when the week
// has no reading to scale to.
double splitPercent(WeekReport &report, double local) {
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
    for (auto it = tally.projects.begin(); it != tally.projects.end(); ++it) {
        QString name = budgets.name(it.key());
        if (name.isEmpty())
            name = names.displayName(it.key());
        it->name = toStd(name);
        const auto mergedList = budgets.mergedInto(it.key());
        for (const QString &merged : mergedList)
            it->merged.push_back(toStd(merged));
        it->percent = scale < 0 ? -1 : tally.estimate.value(it.key()) * scale;
        it->tokenShare =
            totalTokens > 0 ? 100.0 * static_cast<double>(it->tokens.total()) / static_cast<double>(totalTokens) : 0;
    }
}

void sortProjects(std::vector<WeekProject> &projects) {
    std::sort(projects.begin(), projects.end(), [](const WeekProject &a, const WeekProject &b) {
        if (a.percent != b.percent)
            return a.percent > b.percent;
        if (a.tokens.total() != b.tokens.total())
            return a.tokens.total() > b.tokens.total();
        return a.path < b.path;
    });
}
}

WeekReport WeekService::build(const Budgets &budgets, const WeekQuery &query) const {
    WeekReport report;
    const std::int64_t now = m_clock.now();
    const WindowSpec &window = m_provider.info().primary();
    report.window = window;
    report.window.primary = true;
    if (window.reset != WindowSpec::Reset::Scheduled) {
        report.error = window.name() + " has no schedule of its own, so it has no weeks to step back through.";
        return report;
    }
    const QString account = query.account.isEmpty() ? toQt(m_provider.accounts().currentAccount()) : query.account;
    const Accounts accounts = m_provider.accounts().accounts();
    report.account = accounts.get(toStd(account));
    if (report.account.id.empty())
        report.account = {toStd(account), toStd(account), {}, {}, false};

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

    const AccountScope scope{toQt(m_provider.info().id), account, attribution};
    const QVector<Row> rows = weekRows(m_reader, scope, span, budgets);
    const QVector<Reading> readings = weekReadings(m_reader, scope, window, span);
    report.known = !readings.isEmpty();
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
    for (const WeekProject &project : std::as_const(tally.projects))
        report.projects.push_back(project);
    sortProjects(report.projects);
    return report;
}
