#include "app/notificationservice.h"
#include "qtstd.h"

#include <string_view>
#include <QCoreApplication>

namespace {
QString percent(double value) { return QString::number(value, 'f', 1) + "%"; }
}

int NotificationService::notifyBudgets(const Budgets &budgets) {
    int sent = 0;
    const auto all = m_provider.accounts().accounts().all();
    for (const Account &account : all) {
        const Report report = m_reports.build(budgets, {toQt(account.id), true});
        // The plan-wide reserve, once per window run and level, like a budget.
        for (const WindowState &window : report.windows) {
            const std::string_view state = window.reserveState();
            if (state != "near" && state != "reached")
                continue;
            const int level = state == "reached" ? 2 : 1;
            if (!m_log.firstTime(
                    {account.id + ":reserve", window.spec.id, window.resetsAt, level, m_provider.info().id}))
                continue;
            const QString which = QCoreApplication::translate("Daemon", qPrintable(toQt(window.spec.name())));
            const QString title =
                level == 2
                    ? QCoreApplication::translate("Daemon", "The plan's %1 reserve is reached").arg(which)
                    : QCoreApplication::translate("Daemon", "The plan's %1 reserve is about to be reached").arg(which);
            const QString body =
                QCoreApplication::translate("Daemon", "~%1 of the plan used, the last %2 is held for reserve users; "
                                                      "every other project is blocked once it is reached")
                    .arg(percent(window.current), percent(window.reserve));
            m_notifier.notify({toStd(title), toStd(body), level == 2});
            ++sent;
        }
        for (const auto &p : report.projects) {
            for (const WindowState &window : report.windows) {
                const WindowUsage usage = p.usage(window.spec.id);
                const std::string_view state = usage.budgetState();
                if (state != "near" && state != "over")
                    continue;
                const int level = state == "over" ? 2 : 1;
                if (!m_log.firstTime(
                        {account.id + ":" + p.path, window.spec.id, window.resetsAt, level, m_provider.info().id}))
                    continue;
                const QString which = QCoreApplication::translate("Daemon", qPrintable(toQt(window.spec.name())));
                // A project the default budget holds has none of its own: say so.
                const QString title =
                    usage.budgetDefault
                        ? (level == 2 ? QCoreApplication::translate("Daemon", "%1 is over the default %2 budget")
                                      : QCoreApplication::translate("Daemon", "%1 is near the default %2 budget"))
                              .arg(toQt(p.name), which)
                        : (level == 2 ? QCoreApplication::translate("Daemon", "%1 is over its %2 budget")
                                      : QCoreApplication::translate("Daemon", "%1 is near its %2 budget"))
                              .arg(toQt(p.name), which);
                const QString body = QCoreApplication::translate("Daemon", "~%1 of the plan used, budget %2")
                                         .arg(percent(usage.percent), percent(usage.budget));
                m_notifier.notify({toStd(title), toStd(body), level == 2});
                ++sent;
            }
        }
    }
    return sent;
}
