#pragma once

#include "app/reportservice.h"
#include "domain/provider.h"
#include "domain/notification_log.h"
#include "domain/notifier.h"

// Tells the person when a project nears (80%) or reaches a budget, once per
// window.
class NotificationService {
  public:
    NotificationService(const Provider &provider, const ReportService &reports, NotificationLog &log,
                        Notifier &notifier)
        : m_provider(provider), m_reports(reports), m_log(log), m_notifier(notifier) {}

    // One pass over every account (the switcher can be running sessions on
    // more than one), refitting each one's calibration. Returns how many
    // alerts went out.
    int notifyBudgets(const Budgets &budgets);

  private:
    // The alerts for one account's report: the plan's reserve, then each
    // project's budgets. Each returns how many went out.
    int notifyReserve(const Account &account, const Report &report);
    int notifyProjects(const Account &account, const Report &report);

    const Provider &m_provider;
    const ReportService &m_reports;
    NotificationLog &m_log;
    Notifier &m_notifier;
};
