#pragma once

#include "domain/account_source.h"

// agy signs in one account at a time and `agy usage` names none, so there is
// one account, and every row and reading belongs to it.
class AgyAccounts : public AccountSource {
  public:
    static constexpr const char *Id = "main";

    [[nodiscard]] Accounts accounts() const override;
    [[nodiscard]] std::string currentAccount() const override { return Id; }
    [[nodiscard]] std::string commandLineAccount() const override { return Id; }
    [[nodiscard]] std::map<std::string, std::vector<SessionSpan>> sessionSpans() const override { return {}; }
    [[nodiscard]] std::int64_t primaryParkedAt() const override { return 0; }
};
