#pragma once

#include "domain/plan_source.h"

#include <QJsonObject>
#include <cstdint>

// Omarchy's Agents panel already polls Anthropic's usage endpoint; its record
// (ClaudePaths::omarchyUsage) covers the time no Claude Code session is open, when
// usage from claude.ai or another machine still moves the plan.
class ClaudePlan : public PlanSource {
  public:
    [[nodiscard]] std::vector<Reading> readings(const std::string &primary) const override;
    [[nodiscard]] std::int64_t changedAt() const override;
    [[nodiscard]] std::map<std::string, std::int64_t> scheduleResets() const override;

    // The readings in a record; one from before accounts lists a single
    // account at the top level, which is the primary one.
    static std::vector<Reading> fromRecord(const QJsonObject &record, const std::string &primary = "main");
};
