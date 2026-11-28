#pragma once

#include "app/calibration.h"
#include "domain/budgets.h"
#include "domain/report.h"
#include "infra/claude/accounts.h"

#include <QJsonObject>
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

class Store;

namespace Reports {
QString displayName(const QString &path);
// Builds one account's report from the store: only the responses its
// sessions made, against its own plan's readings. The calibration is cached
// per account and refitted when older than five minutes, or always with
// refit. An empty account means the one this process runs as.
Report build(Store &store, const Budgets &budgets, qint64 now, const QString &account = {}, bool refit = false);
// Which account a response came from. Transcripts are shared between
// accounts, so this pieces it together from every account's session-env
// folders, what the hook and status line recorded, and the "you've hit your
// weekly limit" messages, whose reset time names the account and after
// which that account can't answer until it resets.
class Attribution {
  public:
    Attribution(Store &store, const Accounts &accounts);
    [[nodiscard]] QString account(const QString &session, qint64 ts) const;
    // Whether an account could have answered at ts: it existed, and hadn't
    // hit its weekly limit.
    [[nodiscard]] bool available(const QString &account, qint64 ts) const;
    // The account whose weekly schedule a reset time matches.
    [[nodiscard]] QString owner(qint64 resetsAt) const;

  private:
    QString m_primary;
    QHash<QString, qint64> m_phase, m_born;
    QStringList m_accounts;
    QHash<QString, QVector<Accounts::Span>> m_spans;
    QHash<QString, QVector<QPair<qint64, qint64>>> m_exhausted;
};
// Records that a session runs as an account from now on (hook, status line).
void recordSession(Store &store, const QString &session, const QString &account, qint64 now);
// Steps of one window of one account, with the samples behind them; for
// `allot calibration --check`.
void calibrationData(Store &store, const QString &account, const QString &window, qint64 now,
                     QVector<Reading> *readings, QVector<Sample> *samples);
}
