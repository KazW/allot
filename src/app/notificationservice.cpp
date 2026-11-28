#include "app/notificationservice.h"

#include <QCoreApplication>

namespace {
QString percent(double value) { return QString::number(value, 'f', 1) + "%"; }
}

int NotificationService::notifyBudgets(const Budgets &budgets) {
    int sent = 0;
    for (const Account &account : m_provider.accounts().accounts().all()) {
        const Report report = m_reports.build(budgets, {account.id, true});
        for (const auto &p : report.projects) {
            for (const WindowState &window : report.windows) {
                const WindowUsage usage = p.usage(window.spec.id);
                const QString state = usage.state();
                if (state != "near" && state != "over")
                    continue;
                const int level = state == "over" ? 2 : 1;
                if (!m_log.firstTime(
                        {account.id + ":" + p.path, window.spec.id, window.resetsAt, level, m_provider.info().id}))
                    continue;
                const QString which = QCoreApplication::translate("Daemon", qPrintable(window.spec.name()));
                const QString title =
                    level == 2 ? QCoreApplication::translate("Daemon", "%1 is over its %2 budget").arg(p.name, which)
                               : QCoreApplication::translate("Daemon", "%1 is near its %2 budget").arg(p.name, which);
                const QString body = QCoreApplication::translate("Daemon", "~%1 of the plan used, budget %2")
                                         .arg(percent(usage.percent), percent(usage.budget));
                m_notifier.notify({title, body, level == 2});
                ++sent;
            }
        }
    }
    return sent;
}
