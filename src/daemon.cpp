#include "daemon.h"

#include "budgets.h"
#include "paths.h"
#include "readings.h"
#include "report.h"
#include "scanner.h"
#include "store.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QSqlQuery>
#include <QTextStream>

Daemon::Daemon(QObject *parent) : QObject(parent) {
    m_timer.setInterval(30000);
    connect(&m_timer, &QTimer::timeout, this, &Daemon::tick);
}

void Daemon::start() {
    tick();
    m_timer.start();
}

namespace {
QString percent(double value) { return QString::number(value, 'f', 1) + "%"; }

void notify(const QString &title, const QString &body, bool critical) {
    QProcess::startDetached("notify-send", {"-a", "allot", "-i", "allot", "-u", critical ? "critical" : "normal",
                                            title, body});
}
}

void Daemon::tick() {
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
    const Report report = Reports::build(store, budgets, QDateTime::currentMSecsSinceEpoch(), account.id, true);
    for (const auto &p : report.projects) {
        const QPair<const WindowUsage *, const WindowState *> windows[] = {
            {&p.weekly, &report.weekly}, {&p.session, &report.session}, {&p.fable, &report.fable}};
        for (const auto &[usage, window] : windows) {
            const QString state = usage->state();
            if (state != "near" && state != "over")
                continue;
            const int level = state == "over" ? 2 : 1;
            QSqlQuery q(store.db());
            q.prepare("INSERT OR IGNORE INTO notified(project, window, resets_at, level) VALUES(?, ?, ?, ?)");
            q.addBindValue(account.id + ":" + p.path);
            q.addBindValue(window->window);
            q.addBindValue(window->resetsAt);
            q.addBindValue(level);
            if (!q.exec() || q.numRowsAffected() == 0)
                continue;
            const QString which = window->window == "weekly"  ? QCoreApplication::translate("Daemon", "weekly")
                                : window->window == "session" ? QCoreApplication::translate("Daemon", "session")
                                                              : QCoreApplication::translate("Daemon", "Fable");
            const QString title = level == 2
                ? QCoreApplication::translate("Daemon", "%1 is over its %2 budget").arg(p.name, which)
                : QCoreApplication::translate("Daemon", "%1 is near its %2 budget").arg(p.name, which);
            const QString body = QCoreApplication::translate("Daemon", "~%1 of the plan used, budget %2")
                                     .arg(percent(usage->percent), percent(usage->budget));
            notify(title, body, level == 2);
        }
    }
    }
}
