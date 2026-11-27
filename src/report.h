#pragma once

#include "budgets.h"
#include "calibration.h"
#include "usage.h"

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QVector>

class Store;

// One limit window right now: the plan's official percentage and how much of
// it this machine's projects account for.
struct WindowState {
    QString window;
    bool known = false;       // a reading exists for the current window
    double current = -1;      // official percent now, extrapolated past the last reading
    double reading = -1;      // the last official reading
    qint64 readingAt = 0;
    qint64 start = 0;
    qint64 resetsAt = 0;
    double local = 0;         // percent the projects below account for
    double elsewhere = 0;     // percent no local transcript explains
    Fit fit;
    // Fable's allowance counts only Fable responses.
    bool counts(const QString &family) const { return window != "fable" || family.startsWith("fable"); }
};

struct WindowUsage {
    double percent = -1;  // estimated percent of the plan's window; -1 unknown
    double budget = -1;   // the project's budget; -1 none
    Tokens tokens;
    QString state() const;  // "none", "ok", "near" (80% of budget), "over"
};

struct ProjectUsage {
    QString path;
    QString name;
    qint64 lastActive = 0;
    Tokens total;
    WindowUsage weekly, session, fable;
    QMap<QString, Tokens> weeklyByModel;
    QString state() const;  // the worst of the windows
    WindowUsage &usage(const QString &window);
    const WindowUsage &usage(const QString &window) const;
};

struct Report {
    qint64 now = 0;
    WindowState weekly, session, fable;
    QVector<ProjectUsage> projects;
    QVector<const WindowState *> windows() const { return {&weekly, &session, &fable}; }  // busiest this week first

    // The project a directory belongs to: the longest project path that is
    // the directory or one of its parents.
    const ProjectUsage *find(const QString &directory) const;
    QJsonObject toJson() const;
    static QJsonObject projectJson(const ProjectUsage &p);
    static QJsonObject windowJson(const WindowState &w);
};

namespace Reports {
QString displayName(const QString &path);
// Builds the report from the store. The calibration is cached in the store
// and refitted when older than five minutes, or always with refit.
Report build(Store &store, const Budgets &budgets, qint64 now, bool refit = false);
}
