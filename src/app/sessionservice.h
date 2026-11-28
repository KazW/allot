#pragma once

#include "app/budgetservice.h"
#include "app/readingservice.h"
#include "app/reportservice.h"
#include "app/syncservice.h"
#include "domain/clock.h"
#include "domain/provider.h"
#include "domain/session.h"
#include "domain/usage_store.h"

#include <optional>

// What allot does when the agent calls it for a running session: notes which
// account the session runs as (so its responses are charged to that
// account's plan), takes in what it learned, and answers from the report.
class SessionService {
  public:
    SessionService(const Provider &provider, SyncService &sync, ReadingService &readings, UsageStore &store,
                   const ReportService &reports, BudgetService &budgets, const Clock &clock)
        : m_provider(provider), m_sync(sync), m_readings(readings), m_store(store), m_reports(reports),
          m_budgets(budgets), m_clock(clock) {}

    // The status line: records the session's readings, then the report. A
    // budgets file that can't be read leaves the report without budgets.
    SessionView statusLine(const SessionEvent &event);
    // A prompt is about to be sent. Empty when the budgets can't be read,
    // which must not stop anyone's work.
    std::optional<SessionView> promptSubmitted(const SessionEvent &event);

  private:
    void recordSession(const SessionEvent &event, const QString &account);
    [[nodiscard]] SessionView view(const SessionEvent &event, const Budgets &budgets, const QString &account) const;

    const Provider &m_provider;
    SyncService &m_sync;
    ReadingService &m_readings;
    UsageStore &m_store;
    const ReportService &m_reports;
    BudgetService &m_budgets;
    const Clock &m_clock;
};
