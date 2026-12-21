#pragma once

#include "app/calibration.h"
#include "app/projectnames.h"
#include "domain/budgets.h"
#include "domain/clock.h"
#include "domain/provider.h"
#include "domain/fit_cache.h"
#include "domain/report.h"
#include "domain/usage_store.h"

#include <map>
#include <string>
#include <vector>

// Usage without a metered plan: all-time project totals by recorded account.
using TokenReports = std::map<std::string, Report>;
[[nodiscard]] TokenReports tokenReports(const UsageReader &reader, const std::string &provider, const Clock &clock,
                                        const std::map<std::string, std::string> &aliases = {});

struct ReportRequest {
    std::string account;  // empty: the one this process runs as
    bool refit = false;   // fit the calibration again even when a recent one is cached
    // Project paths to hold to the budgets even when allot has seen no usage
    // there: a folder that isn't inside a known project is listed (at 0%)
    // under the default budget, so a first prompt is capped too.
    // NOLINTNEXTLINE(readability-redundant-member-init): without it, braces that stop at refit warn
    std::vector<std::string> directories = {};
};

// The steps of one window of one account are fitted from these: the
// readings, and the samples of cost behind them.
struct CalibrationData {
    std::vector<Reading> readings;
    std::vector<Sample> samples;
};

// Builds the reports: each project's share of the plan.
class ReportService {
  public:
    ReportService(const MeteredPlan &provider, const UsageReader &reader, FitCache &cache, const ProjectNames &names,
                  const Clock &clock)
        : m_provider(provider), m_reader(reader), m_cache(cache), m_names(names), m_clock(clock) {}

    // One account's report: only the responses its sessions made, against its
    // own plan's readings. The calibration is cached per account and refitted
    // when older than five minutes, or always with refit.
    [[nodiscard]] Report build(const Budgets &budgets, const ReportRequest &request = {}) const;
    // Steps of one window of one account, with the samples behind them; for
    // `allot calibration --check`.
    [[nodiscard]] CalibrationData calibrationData(const std::string &account, const WindowSpec &window) const;

  private:
    const MeteredPlan &m_provider;
    const UsageReader &m_reader;
    FitCache &m_cache;
    const ProjectNames &m_names;
    const Clock &m_clock;
};
