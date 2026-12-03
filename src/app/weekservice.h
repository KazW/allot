#pragma once

#include "app/projectnames.h"
#include "domain/budgets.h"
#include "domain/clock.h"
#include "domain/provider.h"
#include "domain/usage_store.h"
#include "domain/week.h"
#include "domain/week_report.h"

#include <string>

struct WeekQuery {
    std::string account;  // empty: the one this process runs as
    WeekRequest week;
};

// Builds the report of a week gone by, from the responses and readings the
// store kept. It reads what ReportService does but shares none of its code, so
// the two change independently.
class WeekService {
  public:
    WeekService(const Provider &provider, const UsageReader &reader, const ProjectNames &names, const Clock &clock)
        : m_provider(provider), m_reader(reader), m_names(names), m_clock(clock) {}

    // The week of the account's primary window the request names. Projects
    // merged since count under the project they were merged into; budgets are
    // not read for their limits, since they have no history.
    [[nodiscard]] WeekReport build(const Budgets &budgets, const WeekQuery &query) const;

  private:
    const Provider &m_provider;
    const UsageReader &m_reader;
    const ProjectNames &m_names;
    const Clock &m_clock;
};
