#pragma once

#include "domain/push_outbox.h"

#include <cstdint>
#include <functional>
#include <string>

// Pushes one provider's new rows from this machine to the hub, in batches,
// until it has caught up or the hub doesn't take one. A batch is only marked
// pushed once the hub acknowledges it, so a push that fails (the hub is down,
// the machine is offline) is sent again next time; the hub takes a resend once.
// A push holds its provider's lock from reading the cursor to its last move.
class PushService {
  public:
    // The account a session ran as at a moment, as this machine knows it.
    using AccountOf = std::function<std::string(const std::string &session, std::int64_t ts)>;

    struct Setup {
        std::string provider;
        std::string machine;
        int batchSize = 2000;
        int maxBatches = 50;  // per push, so one push can't run on for ever
    };

    PushService(Setup setup, PushLock &lock, PushOutbox &outbox, HubClient &hub, AccountOf accountOf)
        : m_setup(std::move(setup)), m_lock(lock), m_outbox(outbox), m_hub(hub), m_accountOf(std::move(accountOf)) {}

    struct Report {
        int messages = 0;
        int readings = 0;
        int batches = 0;
        std::string error;  // empty when it caught up, or stopped at maxBatches
    };
    [[nodiscard]] Report push();

  private:
    [[nodiscard]] IngestBatch batchOf(const Outgoing &rows) const;

    Setup m_setup;
    PushLock &m_lock;
    PushOutbox &m_outbox;
    HubClient &m_hub;
    AccountOf m_accountOf;
};
