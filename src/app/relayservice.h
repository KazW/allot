#pragma once

#include "domain/cursor_store.h"
#include "domain/push_outbox.h"
#include "domain/usage_source.h"

#include <cstddef>
#include <string>
#include <utility>

// Sends one provider's usage straight from its records to the hub, for a
// machine that keeps no database and runs one agent on one project. The cursor
// moves past a batch only once the hub has taken it, so a push that is cut off
// carries on from there, and what it sent twice the hub counts once.
class RelayService {
  public:
    struct Setup {
        std::string provider;
        std::string machine;
        std::string account;  // whose plan the agent uses; empty when not known
        std::string project;  // the key everything here is counted under
        std::size_t batchSize = 2000;
    };

    RelayService(Setup setup, UsageSource &usage, CursorStore &cursors, HubClient &hub)
        : m_setup(std::move(setup)), m_usage(usage), m_cursors(cursors), m_hub(hub) {}

    struct Report {
        int messages = 0;
        std::string error;  // empty when the hub has everything
    };
    [[nodiscard]] Report relay();

  private:
    // Sends what a scan found, moving the cursor along as the hub takes it;
    // false, with the report's error, when it doesn't.
    [[nodiscard]] bool send(const ScanBatch &found, UsageCursor &sent, Report &report);
    // Stores the cursor; false, with the report's error, when it can't.
    [[nodiscard]] bool keep(const UsageCursor &sent, Report &report);

    Setup m_setup;
    UsageSource &m_usage;
    CursorStore &m_cursors;
    HubClient &m_hub;
};
