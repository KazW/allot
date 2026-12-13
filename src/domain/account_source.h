#pragma once

#include "domain/account.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Where the accounts, and which one is running, come from. The records are
// shared between accounts, so a response belongs to whichever account its
// session was running as at the time.
class AccountSource {
  public:
    AccountSource() = default;
    AccountSource(const AccountSource &) = delete;
    AccountSource &operator=(const AccountSource &) = delete;
    AccountSource(AccountSource &&) = delete;
    AccountSource &operator=(AccountSource &&) = delete;
    virtual ~AccountSource() = default;
    [[nodiscard]] virtual Accounts accounts() const = 0;
    // The account this process runs as: the agent passes its own to hooks and
    // the status line.
    [[nodiscard]] virtual std::string currentAccount() const = 0;
    // For a person at the command line or in the window: the session's
    // account inside the agent, otherwise the one new sessions start as.
    [[nodiscard]] virtual std::string commandLineAccount() const = 0;
    // When each session started running as each account, from what the agent
    // leaves behind for every account.
    [[nodiscard]] virtual std::map<std::string, std::vector<SessionSpan>> sessionSpans() const = 0;
    // When the primary account's login was first moved out of the shared home
    // (ms since epoch); 0 when it never was, or the switcher doesn't seat.
    [[nodiscard]] virtual std::int64_t primaryParkedAt() const = 0;
};
