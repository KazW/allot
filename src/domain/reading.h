#pragma once

#include <QString>
#include <QtGlobal>

// The plan's official utilization of one limit window at one moment.
struct Reading {
    qint64 ts = 0;        // ms since epoch
    QString window;       // "session" (5 hours), "weekly" (7 days), or "fable" (Fable's own 7-day allowance)
    double percent = 0;   // 0-100
    qint64 resetsAt = 0;  // ms since epoch
    QString source;       // "statusline", "omarchy", or "limit" (a "you've hit your limit" message)
    QString session;      // the Claude Code session it came from, when known
    QString account;      // the account it describes; empty: the session's account at ts
};
