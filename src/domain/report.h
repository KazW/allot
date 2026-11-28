#pragma once

#include "domain/account.h"
#include "domain/fit.h"
#include "domain/usage.h"

#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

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
    // How much of its tightest budget the project has left, in percent of
    // the plan; -1 when no window has both a budget and an estimate.
    [[nodiscard]] double remaining() const;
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
