#pragma once

#include "infra/claude/accounts.h"
#include "domain/budgets.h"
#include "app/calibration.h"
#include "domain/usage.h"

#include <QJsonObject>
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

class Store;

// One limit window right now: the plan's official percentage and how much of
// it this machine's projects account for.
struct WindowState {
    QString window;
    bool known = false;   // a reading exists for the current window
    double current = -1;  // official percent now, extrapolated past the last reading
    double reading = -1;  // the last official reading
    qint64 readingAt = 0;
    qint64 start = 0;
    qint64 resetsAt = 0;
    double local = 0;      // percent the projects below account for
    double elsewhere = 0;  // percent no local transcript explains
    Fit fit;
    // Fable's allowance counts only Fable responses.
    [[nodiscard]] bool counts(const QString &family) const { return window != "fable" || family.startsWith("fable"); }
    // Whether to show the window at all. Anthropic dropped the 5-hour
    // window for older accounts, whose usage endpoint reports none (or 0%),
    // so it only shows when the account has 5-hour use to show.
    [[nodiscard]] bool shown() const { return known && (window != "session" || current > 0); }
};

struct WindowUsage {
    double percent = -1;  // estimated percent of the plan's window; -1 unknown
    double budget = -1;   // the project's budget; -1 none
    Tokens tokens;
    [[nodiscard]] QString state() const;  // "none", "ok", "near" (80% of budget), "over"
};

struct ProjectUsage {
    QString path;
    QString name;          // the display name: set by the user, else the folder's
    bool renamed = false;  // name was set with `allot project rename`
    QStringList merged;    // projects whose usage counts here, nearest first
    qint64 lastActive = 0;
    Tokens total;
    WindowUsage weekly, session, fable;
    QMap<QString, Tokens> weeklyByModel;
    [[nodiscard]] QString state() const;  // the worst of the windows
    WindowUsage &usage(const QString &window);
    [[nodiscard]] const WindowUsage &usage(const QString &window) const;
};

struct Report {
    qint64 now = 0;
    Account account;  // whose plan this is
    WindowState weekly, session, fable;
    QVector<ProjectUsage> projects;
    QHash<QString, QString> merges;  // merged project -> the project it ends up in
    [[nodiscard]] QVector<const WindowState *> windows() const {
        return {&weekly, &session, &fable};
    }  // busiest this week first

    // The project a directory belongs to: the longest project path that is
    // the directory or one of its parents. A merged project's paths resolve
    // to the project it was merged into.
    [[nodiscard]] const ProjectUsage *find(const QString &directory) const;
    [[nodiscard]] QJsonObject toJson() const;
    static QJsonObject projectJson(const ProjectUsage &p);
    static QJsonObject windowJson(const WindowState &w);
};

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
