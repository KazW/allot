#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

// One account of a provider, as Omarchy's account switcher keeps it. Each
// account has a home of its own; the records are shared between them, so a response
// belongs to whichever account its session was running as at the time.
struct Account {
    std::string id;     // "main", "work"
    std::string label;  // "Main", "Work"
    std::string home;   // its configuration directory
    std::string plan;   // "Max 20x"
    bool primary = false;
};

// A session started running as an account at a moment; a resumed session can
// change account part way through.
struct SessionSpan {
    std::int64_t since = 0;
    std::string account;
    // The session's record is in the home that holds whichever login is
    // seated, so it belongs to whoever was seated at each moment, not to the
    // account given (the one seated now).
    bool seatedHome = false;
};

// The accounts a person has, one of them primary.
class Accounts {
  public:
    Accounts() = default;
    Accounts(std::vector<Account> accounts, std::string active, std::string seated = {})
        : m_accounts(std::move(accounts)), m_active(std::move(active)), m_seated(std::move(seated)) {}

    [[nodiscard]] const std::vector<Account> &all() const { return m_accounts; }
    [[nodiscard]] Account get(const std::string &id) const;
    [[nodiscard]] std::string primary() const;
    // The account new sessions start as.
    [[nodiscard]] std::string active() const { return m_active.empty() ? primary() : m_active; }
    // Whether the switcher seats one account's login in the shared home (the
    // default one), which every session then starts in.
    [[nodiscard]] bool seating() const { return !m_seated.empty(); }
    // The account whose login sits in the shared home: the primary one when
    // the switcher doesn't seat accounts.
    [[nodiscard]] std::string seated() const;

  private:
    std::vector<Account> m_accounts;
    std::string m_active;
    std::string m_seated;
};
