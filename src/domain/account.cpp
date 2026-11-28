#include "domain/account.h"

Account Accounts::get(const QString &id) const {
    for (const auto &account : m_accounts)
        if (account.id == id)
            return account;
    return {};
}

QString Accounts::primary() const {
    for (const auto &account : m_accounts)
        if (account.primary)
            return account.id;
    return m_accounts.isEmpty() ? QStringLiteral("main") : m_accounts.first().id;
}
