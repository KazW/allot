#include "app/notificationservice.h"

#include "domain/contract.h"

#include <cstddef>
#include <string>
#include <string_view>

int NotificationService::notifyReserve(const Account &account, const Report &report) {
    int sent = 0;
    // The plan-wide reserve, once per window run and level, like a budget.
    for (const WindowState &window : report.windows) {
        const std::string_view state = window.reserveState();
        if (state != "near" && state != "reached")
            continue;
        const int level = state == "reached" ? 2 : 1;
        // The state is only near or reached for a held reserve at a known level.
        ALLOT_EXPECT(window.reserve >= 0 && window.current >= 0);
        if (!m_log.firstTime({account.id + ":reserve", window.spec.id, window.resetsAt, level, m_provider.info().id}))
            continue;
        Notification notification;
        notification.kind = level == 2 ? Notification::Kind::ReserveReached : Notification::Kind::ReserveNear;
        notification.window = window.spec.name();
        notification.percent = window.current;
        notification.limit = window.reserve;
        m_notifier.notify(notification);
        ++sent;
    }
    // At most one notice for each window.
    ALLOT_EXPECT(static_cast<std::size_t>(sent) <= report.windows.size());
    return sent;
}

int NotificationService::notifyProjects(const Account &account, const Report &report) {
    int sent = 0;
    for (const auto &p : report.projects) {
        for (const WindowState &window : report.windows) {
            const WindowUsage usage = p.usage(window.spec.id);
            const std::string_view state = usage.budgetState();
            if (state != "near" && state != "over")
                continue;
            const int level = state == "over" ? 2 : 1;
            // The state is only near or over for a window with a budget and an estimate.
            ALLOT_EXPECT(usage.budget >= 0 && usage.percent >= 0);
            if (!m_log.firstTime(
                    {account.id + ":" + p.path, window.spec.id, window.resetsAt, level, m_provider.info().id}))
                continue;
            Notification notification;
            notification.kind = level == 2 ? Notification::Kind::BudgetOver : Notification::Kind::BudgetNear;
            notification.window = window.spec.name();
            notification.project = p.name;
            notification.byDefault = usage.budgetDefault;
            notification.percent = usage.percent;
            notification.limit = usage.budget;
            m_notifier.notify(notification);
            ++sent;
        }
    }
    // At most one notice for each project and window.
    ALLOT_EXPECT(static_cast<std::size_t>(sent) <= report.projects.size() * report.windows.size());
    return sent;
}

int NotificationService::notifyBudgets(const Budgets &budgets) {
    int sent = 0;
    const auto all = m_provider.accounts().accounts().all();
    for (const Account &account : all) {
        const Report report = m_reports.build(budgets, {account.id, true});
        sent += notifyReserve(account, report);
        sent += notifyProjects(account, report);
    }
    return sent;
}
