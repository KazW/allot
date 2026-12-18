#pragma once

#include "domain/hub_store.h"
#include "domain/outcome.h"
#include "domain/reading.h"
#include "domain/usage.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// How far a machine has pushed one provider's rows to the hub: the last row of
// each kind the hub acknowledged (rows are numbered as they are stored).
// When a project's key changes, the cursor goes back to the first of its
// messages, so the hub gets them again under the new key, and a new round
// begins: a push that was under way can't move the cursor past them.
struct PushCursor {
    std::int64_t messages = 0;
    std::int64_t readings = 0;
    std::int64_t round = 0;
};

// The rows after a cursor, each with its number; messages are named by their
// project's key, never by a path on this machine.
struct Outgoing {
    std::vector<std::pair<std::int64_t, Message>> messages;
    std::vector<std::pair<std::int64_t, Reading>> readings;
};

// What this machine has recorded and not yet pushed.
class PushOutbox {
  public:
    PushOutbox() = default;
    PushOutbox(const PushOutbox &) = delete;
    PushOutbox &operator=(const PushOutbox &) = delete;
    PushOutbox(PushOutbox &&) = delete;
    PushOutbox &operator=(PushOutbox &&) = delete;
    virtual ~PushOutbox() = default;
    // At most `limit` rows of each kind after `after`, in the order stored.
    // Messages of a path that has no key yet are left out; keying it takes
    // the cursor back to them.
    [[nodiscard]] virtual Outgoing pending(const std::string &provider, const PushCursor &after, int limit) const = 0;
    [[nodiscard]] virtual PushCursor pushCursor(const std::string &provider) const = 0;
    // False when it can't be stored, or a new round began since it was read.
    [[nodiscard]] virtual bool setPushCursor(const std::string &provider, const PushCursor &cursor) = 0;
};

// The hub, as a machine that pushes to it sees it.
class HubClient {
  public:
    HubClient() = default;
    HubClient(const HubClient &) = delete;
    HubClient &operator=(const HubClient &) = delete;
    HubClient(HubClient &&) = delete;
    HubClient &operator=(HubClient &&) = delete;
    virtual ~HubClient() = default;
    // Sends a push; a failure (the hub didn't take it) says why.
    virtual Outcome send(const IngestBatch &batch) = 0;
};

// Held while one push of a provider runs, so two processes (the daemon and a
// push by hand) never push its rows at once: an older push that reached the
// hub after a newer one would put back what the newer one put right.
class PushLock {
  public:
    PushLock() = default;
    PushLock(const PushLock &) = delete;
    PushLock &operator=(const PushLock &) = delete;
    PushLock(PushLock &&) = delete;
    PushLock &operator=(PushLock &&) = delete;
    virtual ~PushLock() = default;
    // False when another push holds it, or it can't be taken.
    [[nodiscard]] virtual bool lock(const std::string &provider) = 0;
    // Lets go of one this took.
    virtual void unlock(const std::string &provider) = 0;
};
