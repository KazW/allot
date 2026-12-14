#pragma once

#include "app/budgetservice.h"
#include "app/projectkeys.h"
#include "app/readingservice.h"
#include "app/reportservice.h"
#include "app/syncservice.h"
#include "domain/clock.h"
#include "domain/provider.h"
#include "domain/session.h"
#include "domain/usage_store.h"

#include <optional>
#include <string>
#include <vector>

// What allot does when the agent calls it for a running session: notes which
// account the session runs as (so its responses are charged to that
// account's plan), takes in what it learned, and answers from the report.
class SessionService {
  public:
    // The services a session event calls on.
    struct Services {
        SyncService &sync;
        ReadingService &readings;
        const ReportService &reports;
        BudgetService &budgets;
        ProjectKeys *keys = nullptr;  // the folders' project keys; without them a folder is its own project
    };

    SessionService(const Provider &provider, const Services &services, UsageStore &store, const Clock &clock)
        : m_provider(provider), m_sync(services.sync), m_readings(services.readings), m_store(store),
          m_reports(services.reports), m_budgets(services.budgets), m_keys(services.keys), m_clock(clock) {}

    // The status line: records the session's readings, then the report. A
    // budgets file that can't be read leaves the report without budgets.
    SessionView statusLine(const SessionEvent &event);
    // A prompt is about to be sent. Empty when the budgets can't be read,
    // which must not stop anyone's work.
    [[nodiscard]] std::optional<SessionView> promptSubmitted(const SessionEvent &event);

  private:
    // Whether a status line's numbers are newer than the session's last response.
    [[nodiscard]] bool newerThanItsResponse(const Reading &reading, const SessionEvent &event,
                                            std::int64_t spoke) const;
    void recordSession(const SessionEvent &event, const std::string &account);
    [[nodiscard]] SessionView view(const SessionEvent &event, const Budgets &budgets, const std::string &account) const;

    const Provider &m_provider;
    SyncService &m_sync;
    ReadingService &m_readings;
    UsageStore &m_store;
    const ReportService &m_reports;
    BudgetService &m_budgets;
    ProjectKeys *m_keys;
    const Clock &m_clock;
};
