#pragma once

#include "domain/usage_store.h"

#include <QString>

// What allot does for a running session: notes which account it runs as, so
// its responses are charged to that account's plan.
class SessionService {
  public:
    explicit SessionService(UsageWriter &store) : m_store(store) {}

    // Records that a session runs as an account from now on.
    void recordSession(const SessionAccount &session);

  private:
    UsageWriter &m_store;
};
