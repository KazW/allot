#pragma once

#include "domain/window.h"
#include "domain/plan_source.h"
#include "domain/usage_store.h"
#include "domain/account_source.h"

#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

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
    [[nodiscard]] QString account(const QString &session, qint64 ts) const;
    // Whether an account could have answered at ts: it existed, and hadn't
    // hit its weekly limit.
    [[nodiscard]] bool available(const QString &account, qint64 ts) const;
    // The account whose weekly schedule a reset time matches.
    [[nodiscard]] QString owner(qint64 resetsAt) const;
    // A moment the account's primary window resets at (its schedule repeats
    // from there, both ways); 0 when none is known.
    [[nodiscard]] qint64 phase(const QString &account) const { return m_phase.value(account, 0); }

  private:
    // Construction steps, in order: each reads one kind of record.
    void learnSchedules(const UsageReader &reader, const PlanSource &source);
    void learnBirths();
    void learnLimitHits(const UsageReader &reader);

    QString m_primary;
    QString m_provider;
    QString m_window;  // the primary window's id
    qint64 m_length = 0;
    QHash<QString, qint64> m_phase, m_born;
    QStringList m_accounts;
    QHash<QString, QVector<SessionSpan>> m_spans;
    QHash<QString, QVector<QPair<qint64, qint64>>> m_exhausted;
};
