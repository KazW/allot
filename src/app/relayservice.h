#pragma once

#include "domain/cursor_store.h"
#include "domain/push_outbox.h"
#include "domain/usage_source.h"

#include <cstddef>
#include <cstdint>
#include <functional>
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
        // Asked before each batch, and between the requests of a long one; once true, the rest is left for the next
        // push. Without it there is no limit.
        std::function<bool()> outOfTime = nullptr;
        // The one run every record is known to be of, for a source whose records don't say; one whose records do
        // speaks for itself. Empty when more than one run may have written them.
        UsageAttribution attribution = {};
    };

    RelayService(Setup setup, UsageSource &usage, CursorStore &cursors, HubClient &hub)
        : m_setup(std::move(setup)), m_usage(usage), m_cursors(cursors), m_hub(hub) {}

    enum class Problem : std::uint8_t {
        None,       // the hub has everything
        Refused,    // the hub didn't take it: `reason` says why
        NotKept,    // sent, but the cursor couldn't be stored: it is sent again
        OutOfTime,  // what got through is kept
        Unread,     // `unread` files or folders couldn't be read; the rest was sent
    };
    struct Report {
        int messages = 0;  // how many the hub took, whatever went wrong after
        int limits = 0;    // how many limits it was sent; it refuses those of accounts without usage from here
        Problem problem = Problem::None;
        std::string reason;
        int unread = 0;
    };
    [[nodiscard]] Report relay();

  private:
    // Sends what a scan found, moving the cursor along as the hub takes it;
    // false, with the report's problem, when it doesn't.
    [[nodiscard]] bool send(const ScanBatch &found, UsageCursor &sent, Report &report);
    // Sends the limits of a batch in one request, which its messages went before.
    [[nodiscard]] bool sendLimits(const ScanBatch &found, Report &report);
    // Stores the cursor; false, with the report's problem, when it can't.
    [[nodiscard]] bool keep(const UsageCursor &sent, Report &report);

    Setup m_setup;
    UsageSource &m_usage;
    CursorStore &m_cursors;
    HubClient &m_hub;
};
