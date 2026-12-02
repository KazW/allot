#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>
#include <utility>
#include <cstdint>

// One account of a provider, as Omarchy's account switcher keeps it. Each
// account has a home of its own; the records are shared between them, so a response
// belongs to whichever account its session was running as at the time.
struct Account {
    QString id;     // "main", "work"
    QString label;  // "Main", "Work"
    QString home;   // its configuration directory
    QString plan;   // "Max 20x"
    bool primary = false;
    [[nodiscard]] QJsonObject toJson() const {
        return {{"id", id}, {"label", label}, {"plan", plan}, {"primary", primary}};
    }
};

// A session started running as an account at a moment; a resumed session can
// change account part way through.
struct SessionSpan {
    std::int64_t since = 0;
    QString account;
};

// The accounts a person has, one of them primary.
class Accounts {
  public:
    Accounts() = default;
    Accounts(QVector<Account> accounts, QString active)
        : m_accounts(std::move(accounts)), m_active(std::move(active)) {}

    [[nodiscard]] QVector<Account> all() const { return m_accounts; }
    [[nodiscard]] Account get(const QString &id) const;
    [[nodiscard]] QString primary() const;
    // The account new sessions start as.
    [[nodiscard]] QString active() const { return m_active.isEmpty() ? primary() : m_active; }

  private:
    QVector<Account> m_accounts;
    QString m_active;
};
