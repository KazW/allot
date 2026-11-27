#include "report.h"

#include "readings.h"
#include "store.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlQuery>
#include <algorithm>

QString WindowUsage::state() const {
    if (budget < 0 || percent < 0)
        return "none";
    if (percent >= budget)
        return "over";
    return percent >= 0.8 * budget ? "near" : "ok";
}

QString ProjectUsage::state() const {
    const QStringList order{"none", "ok", "near", "over"};
    QString worst = "none";
    for (const WindowUsage *u : {&weekly, &session, &fable})
        if (order.indexOf(u->state()) > order.indexOf(worst))
            worst = u->state();
    return worst;
}

WindowUsage &ProjectUsage::usage(const QString &window) {
    return window == "session" ? session : window == "fable" ? fable : weekly;
}

const WindowUsage &ProjectUsage::usage(const QString &window) const {
    return window == "session" ? session : window == "fable" ? fable : weekly;
}

const ProjectUsage *Report::find(const QString &directory) const {
    const QString dir = QDir::cleanPath(directory);
    const ProjectUsage *best = nullptr;
    for (const auto &p : projects) {
        if ((dir == p.path || dir.startsWith(p.path + "/")) && (!best || p.path.size() > best->path.size()))
            best = &p;
    }
    return best;
}

namespace {
QJsonObject tokensJson(const Tokens &t) {
    return {{"input", t.input}, {"output", t.output}, {"cacheWrite5m", t.cacheWrite5m},
            {"cacheWrite1h", t.cacheWrite1h}, {"cacheRead", t.cacheRead}, {"total", t.total()}};
}

QJsonValue maybe(double value) { return value < 0 ? QJsonValue() : QJsonValue(std::round(value * 100) / 100); }

QJsonObject usageJson(const WindowUsage &u) {
    return {{"percent", maybe(u.percent)}, {"budget", maybe(u.budget)}, {"state", u.state()},
            {"tokens", tokensJson(u.tokens)}};
}

QString iso(qint64 ms) { return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate) : QString(); }
}

QJsonObject Report::projectJson(const ProjectUsage &p) {
    QJsonObject models;
    for (auto it = p.weeklyByModel.begin(); it != p.weeklyByModel.end(); ++it)
        models.insert(it.key(), tokensJson(it.value()));
    return {{"path", p.path}, {"name", p.name}, {"state", p.state()}, {"lastActive", iso(p.lastActive)},
            {"weekly", usageJson(p.weekly)}, {"session", usageJson(p.session)}, {"fable", usageJson(p.fable)},
            {"weeklyByModel", models},
            {"allTime", tokensJson(p.total)}};
}

QJsonObject Report::windowJson(const WindowState &w) {
    return {{"known", w.known}, {"percent", maybe(w.current)}, {"lastReading", maybe(w.reading)},
            {"lastReadingAt", iso(w.readingAt)}, {"start", iso(w.start)}, {"resetsAt", iso(w.resetsAt)},
            {"local", maybe(w.local)}, {"elsewhere", maybe(w.elsewhere)},
            {"calibration", QJsonObject{{"calibrated", w.fit.calibrated}, {"steps", w.fit.intervals},
                                        {"stepsFromElsewhere", w.fit.outliers},
                                        {"error", std::round(w.fit.rmse * 100) / 100}}}};
}

QJsonObject Report::toJson() const {
    QJsonArray list;
    for (const auto &p : projects)
        list.append(projectJson(p));
    return {{"generatedAt", iso(now)}, {"weekly", windowJson(weekly)}, {"session", windowJson(session)},
            {"fable", windowJson(fable)}, {"projects", list}};
}

namespace Reports {
// A worktree workspace (a bare repo in <name>/.repo, as mkws makes, or
// <name>/.bare) puts every checkout in a folder named after its branch, so
// "master" alone says nothing: name it "<name>/master".
QString displayName(const QString &path) {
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
};

Fit cachedFit(Store &store, const QString &window, const QVector<Reading> &readings, const QVector<Row> &rows,
              qint64 now, bool refit) {
    const QString key = "fit." + window;
    const qint64 at = store.meta(key + ".at").toLongLong();
    if (!refit && now - at < 5 * 60 * 1000 && now >= at) {
        const Fit cached = Fit::fromJson(QJsonDocument::fromJson(store.meta(key).toUtf8()).object());
        if (!cached.window.isEmpty())
            return cached;
    }
    QVector<Sample> samples;
    samples.reserve(rows.size());
    for (const auto &r : rows)
        if (window != "fable" || r.family.startsWith("fable"))
            samples.append({r.ts, r.family, r.units});
    // The session window moves about seven times faster than the weekly one
    // for the same usage, so it can afford a coarser step.
    const Fit fit = Calibration::fit(window, readings, samples, window == "session" ? 1.0 : 0.5);
    store.setMeta(key, QString::fromUtf8(QJsonDocument(fit.toJson()).toJson(QJsonDocument::Compact)));
    store.setMeta(key + ".at", QString::number(now));
    return fit;
}

void fillWindow(WindowState &w, const QVector<Reading> &readings, qint64 now) {
    const qint64 length = Readings::windowLength(w.window);
    w.start = now - length;
    if (readings.isEmpty())
        return;
    const Reading &last = readings.last();
    w.reading = last.percent;
    w.readingAt = last.ts;
    w.resetsAt = last.resetsAt;
    if (last.resetsAt > 0 && now >= last.resetsAt) {
        // The window reset since the last reading: a new one began then.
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

Report build(Store &store, const Budgets &budgets, qint64 now, bool refit) {
    Report report;
    report.now = now;
    report.weekly.window = "weekly";
    report.session.window = "session";
    report.fable.window = "fable";

    // Two weeks of responses cover the current weekly window and enough
    // history for the calibration.
    QVector<Row> rows;
    QSqlQuery q(store.db());
    q.prepare("SELECT ts, project, family, model, input, output, cw5m, cw1h, cr FROM messages WHERE ts >= ? ORDER BY ts");
    q.addBindValue(now - 15LL * 24 * 3600 * 1000);
    q.exec();
    while (q.next()) {
        Row r{q.value(0).toLongLong(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(),
              {q.value(4).toLongLong(), q.value(5).toLongLong(), q.value(6).toLongLong(), q.value(7).toLongLong(),
               q.value(8).toLongLong()}, 0};
        r.units = r.tokens.units();
        rows.append(r);
    }

    QHash<QString, ProjectUsage> projects;
    q.exec("SELECT project, SUM(input), SUM(output), SUM(cw5m), SUM(cw1h), SUM(cr), MAX(ts) FROM messages GROUP BY project");
    while (q.next()) {
        ProjectUsage p;
        p.path = q.value(0).toString();
        p.name = displayName(p.path);
        p.total = {q.value(1).toLongLong(), q.value(2).toLongLong(), q.value(3).toLongLong(),
                   q.value(4).toLongLong(), q.value(5).toLongLong()};
        p.lastActive = q.value(6).toLongLong();
        projects.insert(p.path, p);
    }
    // A budget can name a project that hasn't run yet.
    const auto all = budgets.all();
    for (auto it = all.begin(); it != all.end(); ++it)
        if (!projects.contains(it.key())) {
            ProjectUsage p;
            p.path = it.key();
            p.name = displayName(it.key());
            projects.insert(it.key(), p);
        }

    for (WindowState *w : {&report.weekly, &report.session, &report.fable}) {
        const QVector<Reading> readings = Readings::load(store, w->window, now - 14LL * 24 * 3600 * 1000);
        w->fit = cachedFit(store, w->window, readings, rows, now, refit);
        fillWindow(*w, readings, now);

        // Each project's cost in this window, in the fit's percentage points
        // (or prior price units until it's calibrated).
        QHash<QString, double> estimate;
        double local = 0, sinceReading = 0;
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
            const Budget b = budgets.get(it.key());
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
}
