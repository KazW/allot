#include "app/notificationservice.h"

#include "infra/claude/accounts.h"

#include <QCoreApplication>
#include <array>

namespace {
QString percent(double value) { return QString::number(value, 'f', 1) + "%"; }
}

int NotificationService::notifyBudgets(const Budgets &budgets) {
    int sent = 0;
    for (const Account &account : Accounts::load().all()) {
        const Report report = m_reports.build(budgets, {account.id, true});
        for (const auto &p : report.projects) {
            const std::array<QPair<const WindowUsage *, const WindowState *>, 3> windows{
                {{&p.weekly, &report.weekly}, {&p.session, &report.session}, {&p.fable, &report.fable}}};
            for (const auto &[usage, window] : windows) {
                const QString state = usage->state();
                if (state != "near" && state != "over")
                    continue;
                const int level = state == "over" ? 2 : 1;
                if (!m_log.firstTime({account.id + ":" + p.path, window->window, window->resetsAt, level}))
                    continue;
                const QString which = window->window == "weekly"    ? QCoreApplication::translate("Daemon", "weekly")
                                      : window->window == "session" ? QCoreApplication::translate("Daemon", "session")
                                                                    : QCoreApplication::translate("Daemon", "Fable");
                const QString title =
                    level == 2 ? QCoreApplication::translate("Daemon", "%1 is over its %2 budget").arg(p.name, which)
                               : QCoreApplication::translate("Daemon", "%1 is near its %2 budget").arg(p.name, which);
                const QString body = QCoreApplication::translate("Daemon", "~%1 of the plan used, budget %2")
                                         .arg(percent(usage->percent), percent(usage->budget));
                m_notifier.notify({title, body, level == 2});
                ++sent;
            }
        }
    }
    return sent;
}
