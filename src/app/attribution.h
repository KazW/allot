#pragma once

#include "domain/window.h"
#include "domain/plan_source.h"
#include "domain/usage_store.h"
#include "domain/account_source.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Which account a response came from. The agent's records are shared
// between accounts, so this pieces it together from every account's session-env
// folders, what the hook and status line recorded, and the "you've hit your
// weekly limit" messages, whose reset time names the account and after
// which that account can't answer until it resets.
class Attribution {
  public:
    // The provider's primary window's schedule names the account a reset belongs to.
    Attribution(const ProviderInfo &provider, const UsageReader &reader, const PlanSource &source,
                const AccountSource &accounts);
    [[nodiscard]] std::string account(const std::string &session, std::int64_t ts) const;
    // Whether an account could have answered at ts: it existed, and hadn't
    // hit its weekly limit.
    [[nodiscard]] bool available(const std::string &account, std::int64_t ts) const;
    // The account whose weekly schedule a reset time matches.
    [[nodiscard]] std::string owner(std::int64_t resetsAt) const;
    // A moment the account's primary window resets at (its schedule repeats
    // from there, both ways); 0 when none is known.
    [[nodiscard]] std::int64_t phase(const std::string &account) const {
        const auto found = m_phase.find(account);
        return found != m_phase.end() ? found->second : 0;
    }

  private:
    // Construction steps, in order: each reads one kind of record.
    void learnSchedules(const UsageReader &reader, const PlanSource &source);
    void learnBirths();
    void learnLimitHits(const UsageReader &reader);

    // A session seen running as an account from a moment on.
    struct Seen {
        std::int64_t since = 0;
        std::string account;
    };

    std::string m_primary;
    std::string m_provider;
    std::string m_window;  // the primary window's id
    std::int64_t m_length = 0;
    std::map<std::string, std::int64_t> m_phase, m_born;
    std::vector<std::string> m_accounts;
    std::map<std::string, std::vector<Seen>> m_spans;
    std::map<std::string, std::vector<std::pair<std::int64_t, std::int64_t>>> m_exhausted;
};
