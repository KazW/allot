#include "domain/account.h"

#include <string>

Account Accounts::get(const std::string &id) const {
    for (const auto &account : m_accounts)
        if (account.id == id)
            return account;
    return {};
}

std::string Accounts::primary() const {
    for (const auto &account : m_accounts)
        if (account.primary)
            return account.id;
    return m_accounts.empty() ? std::string("main") : m_accounts.front().id;
}
