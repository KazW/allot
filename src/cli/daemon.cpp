#include "cli/daemon.h"

#include "domain/budgets.h"
#include "infra/paths.h"
#include "infra/claude/readings.h"
#include "app/report.h"
#include "infra/claude/scanner.h"
#include "infra/sqlite/store.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QSqlQuery>
#include <QTextStream>
#include <array>

Daemon::Daemon(QObject *parent) : QObject(parent) {
    m_timer.setInterval(30000);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
}

void Daemon::start() {
    tick();
    m_timer.start();
}

namespace {
QString percent(double value) { return QString::number(value, 'f', 1) + "%"; }

void sendNotification(const QString &title, const QString &body, bool critical) {
    QProcess::startDetached("notify-send",
                            {"-a", "allot", "-i", "allot", "-u", critical ? "critical" : "normal", title, body});
}
}

void Daemon::setNotifier(Notifier notifier) { m_notifier = std::move(notifier); }

void Daemon::tick(qint64 now) {
    if (now <= 0)
        now = QDateTime::currentMSecsSinceEpoch();
    Store store;
    if (!store.ok()) {
        QTextStream(stderr) << "allot daemon: " << store.error() << Qt::endl;
        return;
    }
    Scanner(store, Paths::claudeProjects()).scanAll();

    const QFileInfo omarchy(Paths::omarchyUsage());
    if (omarchy.exists() && omarchy.lastModified().toMSecsSinceEpoch() != m_omarchyModified) {
        m_omarchyModified = omarchy.lastModified().toMSecsSinceEpoch();
        Readings::importOmarchy(store, Accounts::load().primary());
    }

    Budgets budgets;
    QString error;
    if (!budgets.load(&error)) {
        QTextStream(stderr) << "allot daemon: " << error << Qt::endl;
        return;
    }
    // Every account: the switcher can be running sessions on more than one.
    for (const Account &account : Accounts::load().all()) {
        const Report report = Reports::build(store, budgets, now, account.id, true);
        for (const auto &p : report.projects) {
            const std::array<QPair<const WindowUsage *, const WindowState *>, 3> windows{
                {{&p.weekly, &report.weekly}, {&p.session, &report.session}, {&p.fable, &report.fable}}};
            for (const auto &[usage, window] : windows) {
                const QString state = usage->state();
                if (state != "near" && state != "over")
                    continue;
                const int level = state == "over" ? 2 : 1;
                const QString key = account.id + ":" + p.path;
                // A window's reset time is read from the plan, and successive
                // readings (statusline, Omarchy, a limit message) disagree on it
                // by seconds. Keying on the exact value made each drift look like
                // a new window, so the alert repeated. Windows are at least 5
                // hours apart, so a reset within 2 hours of a recorded one (the
                // tolerance the report uses too) is the same window.
                // Two daemons can run at once (nothing locks `allot daemon` to one
                // instance), so the lookup and the insert happen in one write
                // transaction: BEGIN IMMEDIATE takes SQLite's write lock first, and
                // the second process waits (the store's busy timeout) and then sees
                // the first one's row. Only the process that inserted sends. If the
                // database is unavailable, skip the alert: one missed alert beats
                // a flood.
                QSqlQuery tx(store.db());
                if (!tx.exec("BEGIN IMMEDIATE"))
                    continue;
                bool claimed = false;
                QSqlQuery seen(store.db());
                seen.prepare("SELECT 1 FROM notified WHERE project = ? AND window = ? AND level = ?"
                             " AND ABS(resets_at - ?) <= ? LIMIT 1");
                seen.addBindValue(key);
                seen.addBindValue(window->window);
                seen.addBindValue(level);
                seen.addBindValue(window->resetsAt);
                seen.addBindValue(2LL * 3600 * 1000);
                if (seen.exec() && !seen.next()) {
                    seen.finish();
                    QSqlQuery q(store.db());
                    q.prepare("INSERT OR IGNORE INTO notified(project, window, resets_at, level) VALUES(?, ?, ?, ?)");
                    q.addBindValue(key);
                    q.addBindValue(window->window);
                    q.addBindValue(window->resetsAt);
                    q.addBindValue(level);
                    claimed = q.exec() && q.numRowsAffected() > 0;
                }
                seen.finish();
                if (!tx.exec(claimed ? "COMMIT" : "ROLLBACK")) {
                    tx.exec("ROLLBACK");
                    claimed = false;
                }
                if (!claimed)
                    continue;
                const QString which = window->window == "weekly"    ? QCoreApplication::translate("Daemon", "weekly")
                                      : window->window == "session" ? QCoreApplication::translate("Daemon", "session")
                                                                    : QCoreApplication::translate("Daemon", "Fable");
                const QString title =
                    level == 2 ? QCoreApplication::translate("Daemon", "%1 is over its %2 budget").arg(p.name, which)
                               : QCoreApplication::translate("Daemon", "%1 is near its %2 budget").arg(p.name, which);
                const QString body = QCoreApplication::translate("Daemon", "~%1 of the plan used, budget %2")
                                         .arg(percent(usage->percent), percent(usage->budget));
                if (m_notifier)
                    m_notifier(title, body, level == 2);
                else
                    sendNotification(title, body, level == 2);
            }
        }
    }
}
