#pragma once

#include "infra/curl/hubaccess.h"

#include <string>

// What the headless allot is told through its environment. Names and paths
// only: no variable holds a secret.
//   the hub's address and proof of who is asking, as infra/curl/hubaccess.h
//                     lists them (the same as allot-push's)
//   ALLOT_PROVIDER    the provider to show when --provider isn't given
//   ALLOT_ACCOUNT     the account to show when --account isn't given
struct HeadlessConfig {
    HubAccess hub;
    std::string provider;  // may be empty: then the default, or the hub's
    std::string account;   // may be empty: then the hub's first of the provider
    std::string error;     // what is missing to reach the hub; empty when nothing is
};

[[nodiscard]] HeadlessConfig headlessConfig(const Environment &env);
