#include "app/report.h"

#include "infra/paths.h"
#include "infra/claude/readings.h"
#include "infra/sqlite/store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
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
    qsizetype bestLength = -1;
    const auto consider = [&](const QString &path, const ProjectUsage &p) {
        if ((dir == path || dir.startsWith(path + "/")) && path.size() > bestLength) {
            best = &p;
            bestLength = path.size();
        }
    };
    for (const auto &p : projects)
        consider(p.path, p);
    // A merged path is no project of its own any more: the longest match
    // among all paths wins, and a merged one answers with its target.
    for (auto it = merges.begin(); it != merges.end(); ++it)
        for (const auto &p : projects)
            if (p.path == it.value())
                consider(it.key(), p);
    return best;
}

namespace {
QJsonObject tokensJson(const Tokens &t) {
    return {{"input", t.input},
            {"output", t.output},
            {"cacheWrite5m", t.cacheWrite5m},
            {"cacheWrite1h", t.cacheWrite1h},
            {"cacheRead", t.cacheRead},
            {"total", t.total()}};
}

QJsonValue maybe(double value) { return value < 0 ? QJsonValue() : QJsonValue(std::round(value * 100) / 100); }

QJsonObject usageJson(const WindowUsage &u) {
    return {{"percent", maybe(u.percent)},
            {"budget", maybe(u.budget)},
            {"state", u.state()},
            {"tokens", tokensJson(u.tokens)}};
}

QString iso(qint64 ms) { return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate) : QString(); }
}

QJsonObject Report::projectJson(const ProjectUsage &p) {
    QJsonObject models;
    for (auto it = p.weeklyByModel.begin(); it != p.weeklyByModel.end(); ++it)
        models.insert(it.key(), tokensJson(it.value()));
    return {{"path", p.path},
            {"name", p.name},
            {"renamed", p.renamed},
            {"merged", QJsonArray::fromStringList(p.merged)},
            {"state", p.state()},
            {"lastActive", iso(p.lastActive)},
            {"weekly", usageJson(p.weekly)},
            {"session", usageJson(p.session)},
            {"fable", usageJson(p.fable)},
            {"weeklyByModel", models},
            {"allTime", tokensJson(p.total)}};
}

QJsonObject Report::windowJson(const WindowState &w) {
    return {{"known", w.known},
            {"shown", w.shown()},
            {"percent", maybe(w.current)},
            {"lastReading", maybe(w.reading)},
            {"lastReadingAt", iso(w.readingAt)},
            {"start", iso(w.start)},
            {"resetsAt", iso(w.resetsAt)},
            {"local", maybe(w.local)},
            {"elsewhere", maybe(w.elsewhere)},
            {"calibration", QJsonObject{{"calibrated", w.fit.calibrated},
                                        {"steps", w.fit.intervals},
                                        {"stepsFromElsewhere", w.fit.outliers},
                                        {"error", std::round(w.fit.rmse * 100) / 100}}}};
}

QJsonObject Report::toJson() const {
    QJsonArray list;
    for (const auto &p : projects)
        list.append(projectJson(p));
    return {{"generatedAt", iso(now)},        {"account", account.toJson()}, {"weekly", windowJson(weekly)},
            {"session", windowJson(session)}, {"fable", windowJson(fable)},  {"projects", list}};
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

Attribution::Attribution(Store &store, const Accounts &accounts)
    : m_primary(accounts.primary()), m_spans(accounts.sessionSpans()) {
    for (const auto &account : accounts.all())
        m_accounts.append(account.id);
    QSqlQuery q(store.db());
    q.exec("SELECT session, account, since FROM session_accounts");
    while (q.next())
        m_spans[q.value(0).toString()].append({q.value(2).toLongLong(), q.value(1).toString()});

    // Each account's weekly limit resets on its own schedule (Omarchy reports
    // it per account), so a "you've hit your weekly limit · resets <when>"
    // message names its account by the reset alone. That pins the session to
    // the account at that moment, and the account can't answer anyone until
    // the reset.
    // The schedule stays right even when Omarchy's numbers for an account
    // are stale (a lapsed token), so it's read from the record directly.
    q.exec("SELECT account, resets_at FROM readings WHERE window = 'weekly' AND account IS NOT NULL AND resets_at > 0"
           " ORDER BY ts");
    while (q.next())
        m_phase.insert(q.value(0).toString(), q.value(1).toLongLong());
    QFile record(Paths::omarchyUsage());
    if (record.open(QIODevice::ReadOnly)) {
        for (const auto &value : QJsonDocument::fromJson(record.readAll()).object().value("accounts").toArray()) {
            const QJsonObject a = value.toObject();
            for (const auto &limit : a.value("limits").toArray())
                if (limit.toObject().value("label").toString().startsWith("Weekly")) {
                    const qint64 resets = Readings::parseTime(limit.toObject().value("resetsAt"));
                    if (resets > 0 && !m_phase.contains(a.value("id").toString()))
                        m_phase.insert(a.value("id").toString(), resets);
                }
        }
    }
    // An account can't have answered before it existed.
    for (const auto &list : std::as_const(m_spans))
        for (const auto &span : list)
            if (span.account != m_primary && (!m_born.contains(span.account) || span.since < m_born[span.account]))
                m_born[span.account] = span.since;

    q.exec(
        "SELECT ts, session, resets_at FROM readings WHERE source = 'limit' AND window = 'weekly' AND percent >= 100");
    while (q.next()) {
        const QString account = owner(q.value(2).toLongLong());
        if (account.isEmpty())
            continue;
        m_spans[q.value(1).toString()].append({q.value(0).toLongLong(), account});
        m_exhausted[account].append({q.value(0).toLongLong(), q.value(2).toLongLong()});
    }
    for (auto &list : m_spans)
        std::sort(list.begin(), list.end(),
                  [](const Accounts::Span &x, const Accounts::Span &y) { return x.since < y.since; });
}

QString Attribution::owner(qint64 resetsAt) const {
    const qint64 week = 7LL * 24 * 3600 * 1000;
    const qint64 slack = 2LL * 3600 * 1000;
    for (auto it = m_phase.begin(); it != m_phase.end(); ++it) {
        qint64 offset = (resetsAt - it.value()) % week;
        if (offset < 0)
            offset += week;
        if (offset < slack || week - offset < slack)
            return it.key();
    }
    return {};
}

bool Attribution::available(const QString &account, qint64 ts) const {
    if (m_born.contains(account) && ts < m_born.value(account))
        return false;
    const auto exhausted = m_exhausted.value(account);
    return std::none_of(exhausted.begin(), exhausted.end(),
                        [ts](const QPair<qint64, qint64> &span) { return ts > span.first && ts < span.second; });
}

QString Attribution::account(const QString &session, qint64 ts) const {
    const QVector<Accounts::Span> spans = m_spans.value(session);
    // The latest account the session was seen running as, unless that
    // account had already hit its weekly limit: then the response came from
    // another one (the switcher moved the session, or it was resumed there).
    QString best;
    for (const auto &span : spans)
        if (span.since <= ts && available(span.account, ts))
            best = span.account;
    if (!best.isEmpty())
        return best;
    if (!spans.isEmpty() && available(spans.first().account, ts))
        return spans.first().account;
    if (available(m_primary, ts))
        return m_primary;
    for (const auto &account : m_accounts)
        if (available(account, ts))
            return account;
    // Every account was out (extra usage, or a hit message itself): the
    // session's latest known account.
    for (const auto &span : spans)
        if (span.since <= ts)
            best = span.account;
    return !best.isEmpty() ? best : m_primary;
}

void recordSession(Store &store, const QString &session, const QString &account, qint64 now) {
    if (session.isEmpty() || account.isEmpty())
        return;
    // A session's latest account wins from the moment it was first seen
    // running as it; a resumed session that switched gets a new row.
    QSqlQuery q(store.db());
    q.prepare("INSERT OR IGNORE INTO session_accounts(session, account, since) VALUES(?, ?, ?)");
    q.addBindValue(session);
    q.addBindValue(account);
    q.addBindValue(now);
    q.exec();
}

namespace {
struct Row {
    qint64 ts;
    QString project, family, model;
    Tokens tokens;
    double units;
    QString session;
};

QVector<Row> loadRows(Store &store, qint64 since, const QString &account, const Attribution &attribution,
                      const Budgets *budgets = nullptr) {
    QVector<Row> rows;
    QSqlQuery q(store.db());
    q.prepare(
        "SELECT ts, project, family, model, input, output, cw5m, cw1h, cr, session FROM messages WHERE ts >= ? ORDER BY ts");
    q.addBindValue(since);
    q.exec();
    while (q.next()) {
        Row r{q.value(0).toLongLong(),
              q.value(1).toString(),
              q.value(2).toString(),
              q.value(3).toString(),
              {q.value(4).toLongLong(), q.value(5).toLongLong(), q.value(6).toLongLong(), q.value(7).toLongLong(),
               q.value(8).toLongLong()},
              0,
              q.value(9).toString()};
        if (attribution.account(r.session, r.ts) != account)
            continue;
        if (budgets)
            r.project = budgets->resolve(r.project);
        r.units = r.tokens.units();
        rows.append(r);
    }
    return rows;
}

QVector<Reading> loadReadings(Store &store, const QString &window, qint64 since, const QString &account,
                              const Attribution &attribution) {
    QVector<Reading> kept;
    for (const Reading &r : Readings::load(store, window, since)) {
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

Fit cachedFit(Store &store, const QString &account, const QString &window, const QVector<Reading> &readings,
              const QVector<Row> &rows, qint64 now, bool refit) {
    const QString key = "fit." + account + "." + window;
    const qint64 at = store.meta(key + ".at").toLongLong();
    if (!refit && now - at < 5LL * 60 * 1000 && now >= at) {
        const Fit cached = Fit::fromJson(QJsonDocument::fromJson(store.meta(key).toUtf8()).object());
        if (!cached.window.isEmpty())
            return cached;
    }
    QVector<Sample> samples;
    samples.reserve(rows.size());
    for (const auto &r : rows)
        if (window != "fable" || r.family.startsWith("fable"))
            samples.append({r.ts, r.family, r.units});
    const Fit fit = Calibration::fit(window, readings, samples, 1.0);
    store.setMeta(key, QString::fromUtf8(QJsonDocument(fit.toJson()).toJson(QJsonDocument::Compact)));
    store.setMeta(key + ".at", QString::number(now));
    return fit;
}

void fillWindow(WindowState &w, const QVector<Reading> &readings, qint64 now) {
    const qint64 length = Readings::windowLength(w.window);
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
        && (w.window == "session" || now >= last.resetsAt + Readings::windowLength(w.window))) {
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

void calibrationData(Store &store, const QString &account, const QString &window, qint64 now,
                     QVector<Reading> *readings, QVector<Sample> *samples) {
    const Attribution attribution(store, Accounts::load());
    const qint64 since = now - (30LL * 24 * 3600 * 1000);
    *readings = loadReadings(store, window, since, account, attribution);
    for (const Row &r : loadRows(store, since - (8LL * 24 * 3600 * 1000), account, attribution))
        if (window != "fable" || r.family.startsWith("fable"))
            samples->append({r.ts, r.family, r.units});
}

Report build(Store &store, const Budgets &budgets, qint64 now, const QString &accountId, bool refit) {
    const Accounts accounts = Accounts::load();
    const QString account = accountId.isEmpty() ? accounts.current() : accountId;
    const Attribution attribution(store, accounts);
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
    const QVector<Row> rows = loadRows(store, now - (31LL * 24 * 3600 * 1000), account, attribution, &budgets);

    QHash<QString, ProjectUsage> projects;
    QSqlQuery q(store.db());
    q.exec(
        "SELECT project, SUM(input), SUM(output), SUM(cw5m), SUM(cw1h), SUM(cr), MAX(ts) FROM messages GROUP BY project");
    while (q.next()) {
        // A merged project's history counts under the project it was merged into.
        const QString path = budgets.resolve(q.value(0).toString());
        ProjectUsage &p = projects[path];
        p.path = path;
        p.total += Tokens{q.value(1).toLongLong(), q.value(2).toLongLong(), q.value(3).toLongLong(),
                          q.value(4).toLongLong(), q.value(5).toLongLong()};
        p.lastActive = std::max(p.lastActive, q.value(6).toLongLong());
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
            loadReadings(store, w->window, now - (30LL * 24 * 3600 * 1000), account, attribution);
        w->fit = cachedFit(store, account, w->window, readings, rows, now, refit);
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
}
