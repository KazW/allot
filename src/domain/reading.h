#pragma once

#include <string>
#include <string_view>
#include <cstdint>

// The plan's official utilization of one limit window at one moment.
namespace Sources {
// The one source label the rest of allot knows: the provider said the window
// ran out. That is a fact, not a sample, so it is always kept, and it pins
// which account was out of the window and until when.
inline constexpr std::string_view LimitHit{"limit"};
}

struct Reading {
    std::int64_t ts = 0;        // ms since epoch
    std::string window;         // a window id the provider declares (see WindowSpec)
    double percent = 0;         // 0-100
    std::int64_t resetsAt = 0;  // ms since epoch
    std::string source;         // where it came from: an adapter's own label, or Sources::LimitHit
    std::string session;        // the agent session it came from, when known
    std::string account;        // the account it describes; empty: the session's account at ts
    std::string provider;       // whose plan it is; the reading service sets it
};
