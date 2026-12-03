#include "domain/account.h"

#include <algorithm>
#include <string>

Account Accounts::get(const std::string &id) const {
    const auto found = std::find_if(m_accounts.cbegin(), m_accounts.cend(),
                                    [&id](const Account &account) { return account.id == id; });
    return found != m_accounts.cend() ? *found : Account{};
}

std::string Accounts::primary() const {
    const auto found =
        std::find_if(m_accounts.cbegin(), m_accounts.cend(), [](const Account &account) { return account.primary; });
    if (found != m_accounts.cend())
        return found->id;
    return m_accounts.empty() ? std::string("main") : m_accounts.front().id;
}
