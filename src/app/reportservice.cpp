#include "app/reportservice.h"

#include "app/attribution.h"
#include "domain/window.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <algorithm>

// A worktree workspace (a bare repo in <name>/.repo, as mkws makes, or
// <name>/.bare) puts every checkout in a folder named after its branch, so
// "master" alone says nothing: name it "<name>/master".
QString ReportService::displayName(const QString &path) {
    const QFileInfo info(path);
    const QString parent = info.absolutePath();
    if (QFileInfo::exists(parent + "/.repo") || QFileInfo::exists(parent + "/.bare"))
        return QFileInfo(parent).fileName() + "/" + info.fileName();
    return info.fileName();
}

namespace {
struct Row {
    qint64 ts;
    QString project, family, model;
    Tokens tokens;
    double units;
    QString session;
};

QVector<Row> loadRows(const UsageReader &reader, qint64 since, const QString &account, const Attribution &attribution,
                      const Budgets *budgets = nullptr) {
    QVector<Row> rows;
    for (const Message &m : reader.messages(since)) {
        Row r{m.ts, m.project, m.family, m.model, m.tokens, 0, m.session};
        if (attribution.account(r.session, r.ts) != account)
            continue;
        if (budgets)
            r.project = budgets->resolve(r.project);
        r.units = r.tokens.units();
        rows.append(r);
    }
    return rows;
}

QVector<Reading> loadReadings(const UsageReader &reader, const QString &window, qint64 since, const QString &account,
                              const Attribution &attribution) {
    QVector<Reading> kept;
    ReadingQuery query;
    query.window = window;
    query.since = since;
    for (const Reading &r : reader.readings(query)) {
        // A limit message belongs to the account whose schedule its reset
        // matches, whoever the session was before.
        QString owner = r.account;
        if (owner.isEmpty() && r.source == "limit")
            owner = attribution.owner(r.resetsAt);
        if (owner.isEmpty())
            owner = attribution.account(r.session, r.ts);
        if (owner == account)
            kept.append(r);
    }
    return kept;
}

Fit cachedFit(FitCache &cache, const QString &account, const QString &window, const QVector<Reading> &readings,
              const QVector<Row> &rows, qint64 now, bool refit) {
    const CachedFit cached = cache.load(account, window);
    if (!refit && now - cached.at < 5LL * 60 * 1000 && now >= cached.at && !cached.fit.window.isEmpty())
        return cached.fit;
    QVector<Sample> samples;
    samples.reserve(rows.size());
    for (const auto &r : rows)
        if (window != "fable" || r.family.startsWith("fable"))
            samples.append({r.ts, r.family, r.units});
    const Fit fit = Calibration::fit(window, readings, samples, 1.0);
    cache.save(account, window, {fit, now});
    return fit;
}

void fillWindow(WindowState &w, const QVector<Reading> &readings, qint64 now) {
    const qint64 length = Windows::length(w.window);
    w.start = now - length;
    if (readings.isEmpty())
        return;
    // The current level is the highest reading of the latest window, from
    // when it was first reached: a session's status line can repeat an
    // older, lower header.
    Reading last = readings.first();
    for (const Reading &r : readings)
        if (r.ts >= last.ts)
            last = r;
    for (const Reading &r : readings) {
        if (std::llabs(r.resetsAt - last.resetsAt) > 2LL * 3600 * 1000)
            continue;
        if (r.percent > last.percent + 1e-9 || (std::abs(r.percent - last.percent) < 1e-9 && r.ts < last.ts))
            last = r;
    }
    w.reading = last.percent;
    w.readingAt = last.ts;
    w.resetsAt = last.resetsAt;
    if (last.resetsAt > 0 && now >= last.resetsAt
        && (w.window == "session" || now >= last.resetsAt + Windows::length(w.window))) {
        // The window is over and nothing has read the next one. A 5-hour
        // window only starts with the next message, so it can't be inferred.
        w.reading = -1;
        w.readingAt = 0;
        w.resetsAt = 0;
        return;
    }
    if (last.resetsAt > 0 && now >= last.resetsAt) {
        // The weekly window reset since the last reading: a new one began then.
        w.start = last.resetsAt;
        w.resetsAt = last.resetsAt + length;
        w.reading = 0;
        w.readingAt = last.resetsAt;
    } else if (last.resetsAt > 0) {
        w.start = last.resetsAt - length;
    }
    w.known = true;
}
}

CalibrationData ReportService::calibrationData(const QString &account, const QString &window) const {
    const qint64 now = m_clock.now();
    const Attribution attribution(m_reader, m_readings, Accounts::load());
    const qint64 since = now - (30LL * 24 * 3600 * 1000);
    CalibrationData data;
    data.readings = loadReadings(m_reader, window, since, account, attribution);
    for (const Row &r : loadRows(m_reader, since - (8LL * 24 * 3600 * 1000), account, attribution))
        if (window != "fable" || r.family.startsWith("fable"))
            data.samples.append({r.ts, r.family, r.units});
    return data;
}

Report ReportService::build(const Budgets &budgets, const ReportRequest &request) const {
    const qint64 now = request.now > 0 ? request.now : m_clock.now();
    const Accounts accounts = Accounts::load();
    const QString account = request.account.isEmpty() ? accounts.current() : request.account;
    const Attribution attribution(m_reader, m_readings, accounts);
    Report report;
    report.now = now;
    report.account = accounts.get(account);
    if (report.account.id.isEmpty())
        report.account = {account, account, {}, {}, false};
    report.weekly.window = "weekly";
    report.session.window = "session";
    report.fable.window = "fable";

    // A month of this account's responses covers the current windows and
    // the history the calibration learns from (limit hits included).
    const QVector<Row> rows = loadRows(m_reader, now - (31LL * 24 * 3600 * 1000), account, attribution, &budgets);

    QHash<QString, ProjectUsage> projects;
    for (const ProjectTotal &t : m_reader.projectTotals()) {
        // A merged project's history counts under the project it was merged into.
        const QString path = budgets.resolve(t.project);
        ProjectUsage &p = projects[path];
        p.path = path;
        p.total += t.tokens;
        p.lastActive = std::max(p.lastActive, t.lastActive);
    }
    // A budget can name a project that hasn't run yet; so can a merge or a name.
    QStringList known = budgets.merges().values();
    known += budgets.names().keys();
    const auto all = budgets.all();
    for (auto it = all.begin(); it != all.end(); ++it)
        known.append(it.key());
    for (const QString &path : std::as_const(known)) {
        const QString root = budgets.resolve(path);
        if (!projects.contains(root))
            projects[root].path = root;
    }
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        it->renamed = !budgets.name(it.key()).isEmpty();
        it->name = it->renamed ? budgets.name(it.key()) : displayName(it.key());
        it->merged = budgets.mergedInto(it.key());
    }
    // Each merged path points straight at the project it ends up in, so a
    // chain resolves in one step.
    const auto links = budgets.merges();
    for (auto it = links.begin(); it != links.end(); ++it)
        report.merges.insert(it.key(), budgets.resolve(it.key()));

    for (WindowState *w : {&report.weekly, &report.session, &report.fable}) {
        const QVector<Reading> readings =
            loadReadings(m_reader, w->window, now - (30LL * 24 * 3600 * 1000), account, attribution);
        w->fit = cachedFit(m_cache, account, w->window, readings, rows, now, request.refit);
        fillWindow(*w, readings, now);

        // Each project's cost in this window, in the fit's percentage points
        // (or prior price units until it's calibrated).
        QHash<QString, double> estimate;
        double local = 0;
        double sinceReading = 0;
        for (const auto &r : rows) {
            if (r.ts < w->start || r.ts > now || !w->counts(r.family))
                continue;
            const double pct = w->fit.percentFor(r.family, r.units);
            estimate[r.project] += pct;
            local += pct;
            if (r.ts > w->readingAt)
                sinceReading += pct;
            ProjectUsage &p = projects[r.project];
            p.usage(w->window).tokens += r.tokens;
            if (w->window == "weekly")
                p.weeklyByModel[r.model] += r.tokens;
        }

        double scale = 1;
        if (w->fit.calibrated) {
            // Usage after the last reading isn't in it yet; add what the fit
            // says it cost.
            w->current = w->known ? w->reading + sinceReading : local;
            if (local > w->current && local > 0)
                scale = w->current / local;
            w->local = local * scale;
            w->elsewhere = std::max(0.0, w->current - w->local);
        } else if (w->known) {
            // Uncalibrated: everything on the plan is split among local
            // projects by price ratio, and nothing is called elsewhere.
            w->current = w->reading;
            scale = local > 0 ? w->current / local : 0;
            w->local = w->current;
        } else {
            scale = -1;  // No reading at all: tokens only.
        }

        for (auto it = projects.begin(); it != projects.end(); ++it) {
            WindowUsage &u = it->usage(w->window);
            u.percent = scale < 0 ? -1 : estimate.value(it.key()) * scale;
            const Budget b = budgets.effective(it.key());
            u.budget = w->window == "weekly" ? b.weekly : w->window == "session" ? b.session : b.fable;
        }
    }

    report.projects = projects.values().toVector();
    std::sort(report.projects.begin(), report.projects.end(), [](const ProjectUsage &a, const ProjectUsage &b) {
        // Share of the plan first (it weighs models by price); raw cost when
        // there is no reading to share out yet.
        if (a.weekly.percent != b.weekly.percent)
            return a.weekly.percent > b.weekly.percent;
        if (a.weekly.tokens.units() != b.weekly.tokens.units())
            return a.weekly.tokens.units() > b.weekly.tokens.units();
        return a.lastActive > b.lastActive;
    });
    return report;
}
