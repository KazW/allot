#pragma once

#include <QLatin1String>
#include <QString>
#include <cstdint>

// The plan's official utilization of one limit window at one moment.
namespace Sources {
// The one source label the rest of allot knows: the provider said the window
// ran out. That is a fact, not a sample, so it is always kept, and it pins
// which account was out of the window and until when.
inline constexpr QLatin1String LimitHit{"limit"};
}

struct Reading {
    std::int64_t ts = 0;        // ms since epoch
    QString window;             // a window id the provider declares (see WindowSpec)
    double percent = 0;         // 0-100
    std::int64_t resetsAt = 0;  // ms since epoch
    QString source;             // where it came from: an adapter's own label, or Sources::LimitHit
    QString session;            // the agent session it came from, when known
    QString account;            // the account it describes; empty: the session's account at ts
    QString provider;           // whose plan it is; the reading service sets it
};
