#pragma once

#include "app/calibration.h"
#include "app/projectnames.h"
#include "domain/account_source.h"
#include "domain/budgets.h"
#include "domain/clock.h"
#include "domain/provider.h"
#include "domain/fit_cache.h"
#include "domain/reading_source.h"
#include "domain/report.h"
#include "domain/usage_store.h"

#include <QString>
#include <QVector>

struct ReportRequest {
    QString account;     // empty: the one this process runs as
    bool refit = false;  // fit the calibration again even when a recent one is cached
};

// The steps of one window of one account are fitted from these: the
// readings, and the samples of cost behind them.
struct CalibrationData {
    QVector<Reading> readings;
    QVector<Sample> samples;
};

// Builds the reports: each project's share of the plan.
class ReportService {
  public:
    ReportService(const ProviderInfo &provider, const UsageReader &reader, FitCache &cache,
                  const ReadingSource &readings, const AccountSource &accounts, const ProjectNames &names,
                  const Clock &clock)
        : m_provider(provider), m_reader(reader), m_cache(cache), m_readings(readings), m_accounts(accounts),
          m_names(names), m_clock(clock) {}

    // One account's report: only the responses its sessions made, against its
    // own plan's readings. The calibration is cached per account and refitted
    // when older than five minutes, or always with refit.
    [[nodiscard]] Report build(const Budgets &budgets, const ReportRequest &request = {}) const;
    // Steps of one window of one account, with the samples behind them; for
    // `allot calibration --check`.
    [[nodiscard]] CalibrationData calibrationData(const QString &account, const WindowSpec &window) const;

  private:
    const ProviderInfo &m_provider;
    const UsageReader &m_reader;
    FitCache &m_cache;
    const ReadingSource &m_readings;
    const AccountSource &m_accounts;
    const ProjectNames &m_names;
    const Clock &m_clock;
};
