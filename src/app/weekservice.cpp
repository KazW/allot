#include "app/weekservice.h"

#include "app/attribution.h"
#include "app/calibration.h"

#include <QHash>
#include <algorithm>
#include <cmath>

namespace {
constexpr qint64 Day = 24LL * 3600 * 1000;
// Sources disagree about a reset by up to an hour (see Calibration::steps).
constexpr qint64 ResetSlack = 2LL * 3600 * 1000;
// With no reading to say when an account's weeks end, they end on Mondays at
// midnight UTC: stable, so stepping back lands on the same weeks every time.
constexpr qint64 FirstMonday = 4 * Day;

struct Row {
    QString project, family, model;
    Tokens tokens;
    double units;
    qint64 ts;
};
}

WeekReport WeekService::build(const Budgets &budgets, const WeekQuery &query) const {
    WeekReport report;
    const qint64 now = m_clock.now();
    const WindowSpec &window = m_provider.info().primary();
    report.window = window;
    report.window.primary = true;
    if (window.reset != WindowSpec::Reset::Scheduled) {
        report.error = window.name() + " has no schedule of its own, so it has no weeks to step back through.";
        return report;
    }
    const QString account = query.account.isEmpty() ? m_provider.accounts().currentAccount() : query.account;
    const Accounts accounts = m_provider.accounts().accounts();
    report.account = accounts.get(account);
    if (report.account.id.isEmpty())
        report.account = {account, account, {}, {}, false};

    const Attribution attribution(m_provider.info(), m_reader, m_provider.plan(), m_provider.accounts());
    const qint64 phase = attribution.phase(account) > 0 ? attribution.phase(account) : FirstMonday;
    const Weeks::Span thisWeek = Weeks::holding(phase, window.length, now);
    Weeks::Span span = Weeks::holding(phase, window.length, query.week.at > 0 ? query.week.at : now);
    if (query.week.at == 0)
        span = Weeks::shifted(thisWeek, window.length, query.week.offset);
    if (span.start >= thisWeek.end) {
        report.error = "That week hasn't happened yet.";
        return report;
    }
    report.start = span.start;
    report.end = span.end;
    report.offset = static_cast<int>((span.end - thisWeek.end) / window.length);
    const qint64 first = m_reader.firstMessageAt(m_provider.info().id);
    report.hasEarlier = first > 0 && first < span.start;

    // The week's responses from this account, each under the project it counts for now.
    QVector<Row> rows;
    for (const Message &m : m_reader.messages(m_provider.info().id, span.start)) {
        if (m.ts >= span.end || attribution.account(m.session, m.ts) != account)
            continue;
        rows.append({budgets.resolve(m.project), m.family, m.model, m.tokens, m.tokens.units(), m.ts});
    }

    // The week's readings are the ones of the reset that closed it. The plan's
    // level at its end is the highest one: a status line can repeat an older,
    // lower header.
    QVector<Reading> readings;
    ReadingQuery wanted;
    wanted.provider = m_provider.info().id;
    wanted.window = window.id;
    wanted.since = span.start;
    for (const Reading &r : m_reader.readings(wanted)) {
        if (r.resetsAt <= 0 || std::llabs(r.resetsAt - span.end) > ResetSlack)
            continue;
        QString owner = r.account;
        if (owner.isEmpty() && r.source == Sources::LimitHit)
            owner = attribution.owner(r.resetsAt);
        if (owner.isEmpty())
            owner = attribution.account(r.session, r.ts);
        if (owner == account)
            readings.append(r);
    }
    report.known = !readings.isEmpty();
    for (const Reading &r : std::as_const(readings))
        report.percent = std::max(report.percent, r.percent);

    // Each project's cost in percentage points of the plan, from a fit of the
    // week's own steps (or API price ratios until there are enough of them):
    // Anthropic changes the allotment from week to week, so no other week's fit applies.
    QVector<Sample> samples;
    for (const Row &r : std::as_const(rows))
        if (window.counts(r.family))
            samples.append({r.ts, r.family, r.units});
    const Fit fit = Calibration::fit(window, m_provider.info().prices, readings, samples, 1.0);
    report.calibrated = report.known && fit.calibrated;

    QHash<QString, WeekProject> projects;
    QHash<QString, double> estimate;
    double local = 0;
    for (const Row &r : std::as_const(rows)) {
        WeekProject &p = projects[r.project];
        p.path = r.project;
        p.tokens += r.tokens;
        p.byModel[r.model] += r.tokens;
        report.tokens += r.tokens;
        if (!window.counts(r.family))
            continue;
        const double pct = fit.percentFor(r.family, r.units, m_provider.info().prices);
        estimate[r.project] += pct;
        local += pct;
    }
    double scale = -1;
    if (report.known) {
        if (report.calibrated) {
            scale = local > report.percent && local > 0 ? report.percent / local : 1;
            report.local = local * scale;
            report.elsewhere = std::max(0.0, report.percent - report.local);
        } else {
            scale = local > 0 ? report.percent / local : 0;
            // Usage no message here accounts for is elsewhere, not local.
            report.local = local > 0 ? report.percent : 0;
            report.elsewhere = local > 0 ? 0 : report.percent;
        }
    }
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        it->name = budgets.name(it.key());
        if (it->name.isEmpty())
            it->name = m_names.displayName(it.key());
        it->merged = budgets.mergedInto(it.key());
        it->percent = scale < 0 ? -1 : estimate.value(it.key()) * scale;
        it->tokenShare = report.tokens.total() > 0 ? 100.0 * static_cast<double>(it->tokens.total())
                                                         / static_cast<double>(report.tokens.total())
                                                   : 0;
    }
    report.projects = projects.values().toVector();
    std::sort(report.projects.begin(), report.projects.end(), [](const WeekProject &a, const WeekProject &b) {
        if (a.percent != b.percent)
            return a.percent > b.percent;
        if (a.tokens.total() != b.tokens.total())
            return a.tokens.total() > b.tokens.total();
        return a.path < b.path;
    });
    return report;
}
