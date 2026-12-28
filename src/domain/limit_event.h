#pragma once

#include "domain/usage_attribution.h"

#include <cstdint>
#include <string>

// A limit a provider said an account ran into, as the agent that was refused
// recorded it. It is not usage: nothing was answered, so it has no tokens.
struct LimitEvent {
    std::string provider;
    std::string account;
    std::int64_t ts = 0;       // when it was refused, ms since epoch
    std::int64_t retryAt = 0;  // when the provider said to retry the request, ms since epoch; 0: it didn't say
    std::string session;
    std::string model;
    std::string code;                   // the provider's error code
    std::int64_t resetsAt = 0;          // when the provider said the plan resets, ms since epoch; 0: it didn't say
    UsageAttribution attribution = {};  // which run was refused
};
