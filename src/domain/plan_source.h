#pragma once

#include "domain/reading.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Where a provider's plan limits are read from when no session is talking:
// something that polls them on its own. (The windows the plan has are
// declared in ProviderInfo; the readings of a session come with its events.)
class PlanSource {
  public:
    PlanSource() = default;
    PlanSource(const PlanSource &) = delete;
    PlanSource &operator=(const PlanSource &) = delete;
    PlanSource(PlanSource &&) = delete;
    PlanSource &operator=(PlanSource &&) = delete;
    virtual ~PlanSource() = default;
    // Fetches the plan's limits into the source's own record when the source
    // has to ask for them (slowly, so only a long-running caller does) and is
    // due; a source that is polled by something else has nothing to do. A
    // failed fetch leaves the record as it was.
    virtual void refresh() const {}
    // What the source holds now, for every account it lists; a record from
    // before accounts belongs to the primary one.
    [[nodiscard]] virtual std::vector<Reading> readings(const std::string &primary) const = 0;
    // When the source's record last changed (ms since epoch); 0 when it has none.
    [[nodiscard]] virtual std::int64_t changedAt() const = 0;
    // When each account's primary window resets, by account id, straight from
    // the record: the schedule stays right even when its numbers are stale.
    [[nodiscard]] virtual std::map<std::string, std::int64_t> scheduleResets() const = 0;
};
