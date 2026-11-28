#include "cli/daemon.h"

#include "app/reportservice.h"
#include "domain/budgets.h"
#include "infra/claude/readings.h"
#include "infra/claude/scanner.h"
#include "infra/claude/accounts.h"
#include "infra/paths.h"
#include "runtime.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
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
    Runtime runtime;
    if (!runtime.open()) {
        QTextStream(stderr) << "allot daemon: " << runtime.error() << Qt::endl;
        return;
    }
    Scanner(runtime.store(), Paths::claudeProjects()).scanAll();

    const qint64 changed = runtime.readingSource().changedAt();
    if (changed != 0 && changed != m_omarchyModified) {
        m_omarchyModified = changed;
        runtime.readings().import(runtime.readingSource(), Accounts::load().primary());
    }

    Budgets budgets;
    QString error;
    if (!budgets.load(&error)) {
        QTextStream(stderr) << "allot daemon: " << error << Qt::endl;
        return;
    }
    // Every account: the switcher can be running sessions on more than one.
    for (const Account &account : Accounts::load().all()) {
        const Report report = runtime.reports().build(budgets, {account.id, true, now});
        for (const auto &p : report.projects) {
            const std::array<QPair<const WindowUsage *, const WindowState *>, 3> windows{
                {{&p.weekly, &report.weekly}, {&p.session, &report.session}, {&p.fable, &report.fable}}};
            for (const auto &[usage, window] : windows) {
                const QString state = usage->state();
                if (state != "near" && state != "over")
                    continue;
                const int level = state == "over" ? 2 : 1;
                if (!runtime.store().firstTime({account.id + ":" + p.path, window->window, window->resetsAt, level}))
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
