#include "app/reportservice.h"

#include "app/attribution.h"
#include "domain/window.h"

#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <atomic>
#include <cstdio>

namespace {
// A store that can't save or read shares leaves the report as accurate as it
// can be from the transcripts, so it carries on; the first failure says so on
// stderr (the daemon would otherwise repeat it every tick).
void reportShareFailure(bool saving) {
    static std::atomic<bool> said{false};
    if (!said.exchange(true))
        static_cast<void>(std::fputs(saving ? "allot: can't save the held shares; reports go on without them\n"
                                            : "allot: can't read the held shares; reports go on without them\n",
                                     stderr));
}

struct Row {
    qint64 ts;
    QString origin, project, family, model;  // origin: the project before any merge
    Tokens tokens;
    double units;
    QString session;
};

QVector<Row> loadRows(const UsageReader &reader, const QString &provider, qint64 since, const QString &account,
                      const Attribution &attribution, const Budgets *budgets = nullptr) {
    QVector<Row> rows;
    for (const Message &m : reader.messages(provider, since)) {
        Row r{m.ts, m.project, m.project, m.family, m.model, m.tokens, 0, m.session};
        if (attribution.account(r.session, r.ts) != account)
            continue;
        if (budgets)
            r.project = budgets->resolve(r.project);
        r.units = r.tokens.units();
        rows.append(r);
    }
    return rows;
}

QVector<Reading> loadReadings(const UsageReader &reader, const QString &provider, const QString &window, qint64 since,
                              const QString &account, const Attribution &attribution) {
    QVector<Reading> kept;
    ReadingQuery query;
    query.provider = provider;
    query.window = window;
    query.since = since;
    for (const Reading &r : reader.readings(query)) {
        // A limit message belongs to the account whose schedule its reset
        // matches, whoever the session was before.
        QString owner = r.account;
        if (owner.isEmpty() && r.source == Sources::LimitHit)
            owner = attribution.owner(r.resetsAt);
        if (owner.isEmpty())
            owner = attribution.account(r.session, r.ts);
        if (owner == account)
            kept.append(r);
    }
    return kept;
}

Fit cachedFit(FitCache &cache, const QString &provider, const QString &account, const WindowSpec &window,
              const Prices &prices, const QVector<Reading> &readings, const QVector<Row> &rows, qint64 now,
              bool refit) {
    const CachedFit cached = cache.load(provider, account, window.id);
    if (!refit && now - cached.at < 5LL * 60 * 1000 && now >= cached.at && !cached.fit.window.isEmpty())
        return cached.fit;
    QVector<Sample> samples;
    samples.reserve(rows.size());
    for (const auto &r : rows)
        if (window.counts(r.family))
            samples.append({r.ts, r.family, r.units});
    const Fit fit = Calibration::fit(window, prices, readings, samples, 1.0);
    cache.save(provider, account, window.id, {fit, now});
    return fit;
}

void fillWindow(WindowState &w, const QVector<Reading> &readings, qint64 now) {
    const qint64 length = w.spec.length;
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
    w.lastSeenAt = last.ts;  // the newest reading, whatever level the current one is taken from
    for (const Reading &r : readings) {
        if (std::llabs(r.resetsAt - last.resetsAt) > 2LL * 3600 * 1000)
            continue;
        if (r.percent > last.percent + 1e-9 || (std::abs(r.percent - last.percent) < 1e-9 && r.ts < last.ts))
            last = r;
    }
    // The level is as of the latest reading that agrees with it, not of when
    // it was first reached: what was used since then is already in a reading
    // that still shows it, so adding it again would count it twice. Sources
    // round differently, so a reading within a point below the level agrees.
    qint64 confirmedAt = last.ts;
    for (const Reading &r : readings)
        if (std::llabs(r.resetsAt - last.resetsAt) <= 2LL * 3600 * 1000 && r.percent >= last.percent - 1.0)
            confirmedAt = std::max(confirmedAt, r.ts);
    w.reading = last.percent;
    w.readingAt = confirmedAt;
    w.resetsAt = last.resetsAt;
    if (last.resetsAt > 0 && now >= last.resetsAt
        && (w.spec.reset == WindowSpec::Reset::OnUse || now >= last.resetsAt + length)) {
        // The window is over and nothing has read the next one. A window that
        // only starts with the next message can't be inferred.
        w.reading = -1;
        w.readingAt = 0;
        w.resetsAt = 0;
        // What was sent before the reset belongs to the window that ended.
        if (w.spec.reset == WindowSpec::Reset::OnUse)
            w.start = last.resetsAt;
        return;
    }
    if (last.resetsAt > 0 && now >= last.resetsAt) {
        // A scheduled window reset since the last reading: a new one began then.
        w.start = last.resetsAt;
        w.resetsAt = last.resetsAt + length;
        w.reading = 0;
        w.readingAt = last.resetsAt;
    } else if (last.resetsAt > 0) {
        w.start = last.resetsAt - length;
    }
    w.known = true;
}

// A project's tokens only grow within a window, so its share does too. What a
// project had at the last report stays; what it used since is priced by the fit
// and split of now. Pricing all of it again would move a stopped project's
// share whenever the fit or the other projects did. Projects are held as they
// were before any merge. A project seen for the first time gets what the whole window's usage works out to now. The
// plan's reading is still the total: new usage only takes what is left of it, so shares don't add up to more than the
// plan has used, but nobody's falls below what they had.
WindowShares holdShares(const WindowShares &before, qint64 start, const QHash<QString, double> &computed,
                        const QHash<QString, QHash<QString, double>> &units, const Fit &fit, const Prices &prices,
                        double scale, double plan) {
    WindowShares out;
    // Reset times drift by up to two hours between sources, so a window that
    // starts within that of the stored one is the same.
    const bool same = std::llabs(before.start - start) <= 2LL * 3600 * 1000;
    out.start = same ? before.start : start;
    if (same)
        out.projects = before.projects;
    QSet<QString> keys(out.projects.keyBegin(), out.projects.keyEnd());
    keys.unite(QSet<QString>(computed.keyBegin(), computed.keyEnd()));
    QHash<QString, double> base;
    QHash<QString, double> added;
    double held = 0;    // what retained projects already have
    double adding = 0;  // what new projects and new usage would add
    for (const QString &key : std::as_const(keys)) {
        if (!out.projects.contains(key)) {
            base[key] = 0;
            added[key] = computed.value(key);
            adding += added.value(key);
            continue;
        }
        base[key] = out.projects.value(key).percent;
        held += base[key];
        const auto used = units.value(key);
        for (auto f = used.begin(); f != used.end(); ++f)
            if (const double more = f.value() - out.projects.value(key).counted.value(f.key()); more > 0)
                added[key] += fit.percentFor(f.key(), more, prices) * scale;
        adding += added.value(key);
    }
    double factor = 1;
    // Nothing retained: the first report gets its normal allocation.
    if (plan >= 0 && adding > 0 && !out.projects.isEmpty())
        factor = std::min(1.0, std::max(0.0, plan - held) / adding);
    // A held share can sit below what the fit now says the project used: the
    // earlier reports ran on less of the reading or less imported usage (a
    // first install reading weeks of history, the daemon catching up). Usage
    // allot can see is not "elsewhere", so a share is lifted toward its fresh
    // value with whatever the plan's reading still leaves. It is a floor,
    // never a cut: nobody's falls, and the total stays within the reading.
    QHash<QString, double> lift;
    double lifting = 0;
    if (plan >= 0) {
        for (const QString &key : std::as_const(keys)) {
            const double have = base.value(key) + (added.value(key) * factor);
            if (const double gap = computed.value(key) - have; gap > 1e-9) {
                lift[key] = gap;
                lifting += gap;
            }
        }
        double total = 0;
        for (const QString &key : std::as_const(keys))
            total += base.value(key) + (added.value(key) * factor);
        const double room = std::max(0.0, plan - total);
        const double take = lifting > 0 ? std::min(1.0, room / lifting) : 0;
        for (auto it = lift.begin(); it != lift.end(); ++it)
            it.value() *= take;
    }
    for (const QString &key : std::as_const(keys)) {
        ProjectShare &share = out.projects[key];
        share.percent = base.value(key) + (added.value(key) * factor) + lift.value(key);
        const auto used = units.value(key);
        for (auto f = used.begin(); f != used.end(); ++f)
            share.counted[f.key()] = std::max(share.counted.value(f.key()), f.value());
    }
    return out;
}

// A window that starts with the next response and has ended: the one running
// now began with the first response after the last window's reset (or, when
// that window has run out too, with the first one after its end), and no
// response before that counts.
qint64 startOfUseWindow(const QVector<Row> &rows, const WindowSpec &spec, qint64 since, qint64 now) {
    QVector<qint64> times;
    for (const auto &r : rows)
        if (r.ts >= since && r.ts <= now && spec.counts(r.family))
            times.append(r.ts);
    std::sort(times.begin(), times.end());
    qint64 start = since;
    qint64 end = 0;  // 0: no window has started since the reset
    for (const qint64 t : std::as_const(times))
        if (end == 0 || t >= end) {
            start = t;
            end = t + spec.length;
        }
    // None has started, or the last has ended too: nothing is running, so nothing counts.
    return end == 0 || end <= now ? now + 1 : start;
}
}

CalibrationData ReportService::calibrationData(const QString &account, const WindowSpec &window) const {
    const qint64 now = m_clock.now();
    const Attribution attribution(m_provider.info(), m_reader, m_provider.plan(), m_provider.accounts());
    const qint64 since = now - (30LL * 24 * 3600 * 1000);
    CalibrationData data;
    data.readings = loadReadings(m_reader, m_provider.info().id, window.id, since, account, attribution);
    for (const Row &r :
         loadRows(m_reader, m_provider.info().id, since - (8LL * 24 * 3600 * 1000), account, attribution))
        if (window.counts(r.family))
            data.samples.append({r.ts, r.family, r.units});
    return data;
}

Report ReportService::build(const Budgets &budgets, const ReportRequest &request) const {
    const qint64 now = m_clock.now();
    const Accounts accounts = m_provider.accounts().accounts();
    const QString account = request.account.isEmpty() ? m_provider.accounts().currentAccount() : request.account;
    const Attribution attribution(m_provider.info(), m_reader, m_provider.plan(), m_provider.accounts());
    Report report;
    report.now = now;
    report.account = accounts.get(account);
    if (report.account.id.isEmpty())
        report.account = {account, account, {}, {}, false};
    // The primary window is decided once, with the provider's fallback to its
    // first window, and the report's windows say so: everything downstream
    // reads spec.primary and agrees with Report::primary().
    const QString primaryId = m_provider.info().primary().id;
    for (const WindowSpec &spec : m_provider.info().windows) {
        WindowState state;
        state.spec = spec;
        state.spec.primary = spec.id == primaryId;
        report.windows.append(state);
    }

    // A month of this account's responses covers the current windows and
    // the history the calibration learns from (limit hits included).
    const QVector<Row> rows =
        loadRows(m_reader, m_provider.info().id, now - (31LL * 24 * 3600 * 1000), account, attribution, &budgets);

    QHash<QString, ProjectUsage> projects;
    for (const ProjectTotal &t : m_reader.projectTotals(m_provider.info().id)) {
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
    // A folder allot has no project for yet is one of its own, as long as no
    // known project (or merged path) contains it.
    for (const QString &directory : request.directories) {
        const auto covers = [&](const QString &path) { return directory == path || directory.startsWith(path + "/"); };
        const QStringList merged = budgets.merges().keys();
        const bool inside =
            std::any_of(projects.begin(), projects.end(), [&](const ProjectUsage &p) { return covers(p.path); })
            || std::any_of(merged.begin(), merged.end(), covers);
        if (!inside)
            projects[directory].path = directory;
    }
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        it->reserveUser = budgets.isReserveUser(it.key());
        it->renamed = !budgets.name(it.key()).isEmpty();
        it->name = it->renamed ? budgets.name(it.key()) : m_names.displayName(it.key());
        it->merged = budgets.mergedInto(it.key());
    }
    // Each merged path points straight at the project it ends up in, so a
    // chain resolves in one step.
    const auto links = budgets.merges();
    for (auto it = links.begin(); it != links.end(); ++it)
        report.merges.insert(it.key(), budgets.resolve(it.key()));

    for (WindowState &window : report.windows) {
        WindowState *w = &window;
        const QVector<Reading> readings = loadReadings(m_reader, m_provider.info().id, w->spec.id,
                                                       now - (30LL * 24 * 3600 * 1000), account, attribution);
        w->fit = cachedFit(m_cache, m_provider.info().id, account, w->spec, m_provider.info().prices, readings, rows,
                           now, request.refit);
        fillWindow(*w, readings, now);
        if (!w->known && w->spec.reset == WindowSpec::Reset::OnUse && !readings.isEmpty())
            w->start = startOfUseWindow(rows, w->spec, w->start, now);
        // A window worked out from its first response still resets a length
        // later; alerts are told apart by that time, so each one gets its own.
        // It stays unknown: no reading says so.
        if (!w->known && w->spec.reset == WindowSpec::Reset::OnUse && !readings.isEmpty() && w->start <= now) {
            w->resetsAt = w->start + w->spec.length;
            // Running now, on an account that read the window lately: one
            // that dropped it has only old readings, and no window runs.
            w->inferredActive = now - w->lastSeenAt <= 2 * w->spec.length;
        }

        // Each project's cost in this window, in the fit's percentage points
        // (or prior price units until it's calibrated).
        QHash<QString, double> estimate;
        QHash<QString, QHash<QString, double>> units;  // by project before merging, then family
        QHash<QString, double> original;               // the cost of each of those
        // Retained counts were made from the stored window's start; resets drift
        // between sources, so count units from that same boundary.
        const bool trackable = w->resetsAt > 0;
        const WindowShares before =
            trackable ? m_cache.loadShares(m_provider.info().id, account, w->spec.id) : WindowShares();
        if (before.failed)
            reportShareFailure(false);
        const qint64 unitsFrom =
            before.start > 0 && std::llabs(before.start - w->start) <= 2LL * 3600 * 1000 ? before.start : w->start;
        double local = 0;
        double sinceReading = 0;
        for (const auto &r : rows) {
            if (r.ts > now || !w->spec.counts(r.family))
                continue;
            if (r.ts >= unitsFrom)
                units[r.origin][r.family] += r.units;
            if (r.ts < w->start)
                continue;
            const double pct = w->fit.percentFor(r.family, r.units, m_provider.info().prices);
            estimate[r.project] += pct;
            original[r.origin] += pct;
            local += pct;
            if (r.ts > w->readingAt)
                sinceReading += pct;
            ProjectUsage &p = projects[r.project];
            p.windows[w->spec.id].tokens += r.tokens;
            if (w->spec.primary)
                p.primaryByModel[r.model] += r.tokens;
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

        // A share only grows within a window (see holdShares). A window with
        // no fixed run, where nothing says when it resets, has nothing to hold
        // shares against.
        const bool tracked = scale >= 0 && w->resetsAt > 0;
        WindowShares held;
        if (tracked) {
            QHash<QString, double> computed;
            for (auto it = original.begin(); it != original.end(); ++it)
                computed.insert(it.key(), it.value() * scale);
            held = holdShares(before, w->start, computed, units, w->fit, m_provider.info().prices, scale,
                              w->known ? w->current : -1);
            // Report what was stored: another report may have spent the room
            // the reading leaves first, and what is saved is what later reports
            // will see.
            if (!(held == before)) {
                const WindowShares saved =
                    m_cache.saveShares(m_provider.info().id, account, w->spec.id, held, w->known ? w->current : -1);
                if (saved.failed)
                    reportShareFailure(true);
                else
                    held = saved;
            }
        }
        // The plan-wide reserve in this window; a followed one holds only
        // where the account has the window, like a followed share.
        const Budget reserve = budgets.reserve();
        w->reserve = reserve.effective(w->spec.id, primaryId);
        if (reserve.follows(w->spec.id, primaryId)) {
            if (w->available())
                w->reserveFollows = primaryId;
            else
                w->reserve = -1;
        }
        const QString reserveState = w->reserveState();

        double given = 0;
        for (auto it = projects.begin(); it != projects.end(); ++it) {
            WindowUsage &u = it->windows[w->spec.id];
            u.percent = scale < 0 ? -1 : estimate.value(it.key()) * scale;
            if (tracked) {
                // Shares are held by the project as it was before merges, so an
                // unmerge gives each back its own; a merged one is their sum.
                u.percent = 0;
                for (auto h = held.projects.begin(); h != held.projects.end(); ++h)
                    if (budgets.resolve(h.key()) == it.key())
                        u.percent += h->percent;
            }
            if (!it->reserveUser && (reserveState == "ok" || reserveState == "near" || reserveState == "reached")) {
                u.reserve = reserveState == "ok" ? QString() : reserveState;
                u.reserveRoom = std::max(0.0, w->reserveLine() - w->current);
            }
            given += std::max(0.0, u.percent);
            const Budgets::Applied applied = budgets.applied(it.key());
            u.budgetDefault = applied.byDefault;
            const Budget b = applied.budget;
            u.budget = b.effective(w->spec.id, primaryId);
            if (b.follows(w->spec.id, primaryId)) {
                // A followed share holds only where the account has the window.
                if (w->available())
                    u.budgetFollows = primaryId;
                else
                    u.budget = -1;
            }
        }
        if (tracked && w->fit.calibrated) {
            w->local = given;
            w->elsewhere = std::max(0.0, w->current - w->local);
        }
    }

    report.projects = projects.values().toVector();
    const QString primary = m_provider.info().primary().id;
    std::sort(report.projects.begin(), report.projects.end(), [&](const ProjectUsage &a, const ProjectUsage &b) {
        // Share of the plan first (it weighs models by price); raw cost when
        // there is no reading to share out yet.
        const WindowUsage x = a.usage(primary);
        const WindowUsage y = b.usage(primary);
        if (x.percent != y.percent)
            return x.percent > y.percent;
        if (x.tokens.units() != y.tokens.units())
            return x.tokens.units() > y.tokens.units();
        return a.lastActive > b.lastActive;
    });
    return report;
}
