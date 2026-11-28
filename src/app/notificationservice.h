#pragma once

#include "app/reportservice.h"
#include "domain/account_source.h"
#include "domain/notification_log.h"
#include "domain/notifier.h"

// Tells the person when a project nears (80%) or reaches a budget, once per
// window.
class NotificationService {
  public:
    NotificationService(const ReportService &reports, const AccountSource &accounts, NotificationLog &log,
                        Notifier &notifier)
        : m_reports(reports), m_accounts(accounts), m_log(log), m_notifier(notifier) {}

    // One pass over every account (the switcher can be running sessions on
    // more than one), refitting each one's calibration. Returns how many
    // alerts went out.
    int notifyBudgets(const Budgets &budgets);

  private:
    const ReportService &m_reports;
    const AccountSource &m_accounts;
    NotificationLog &m_log;
    Notifier &m_notifier;
};
