#pragma once

#include "infra/curl/hubaccess.h"

#include <string>

// What allot-push is told through its environment. Names and paths only: no
// variable holds a secret.
//   the hub's address and proof of who is asking, as infra/curl/hubaccess.h
//                     lists them
//   ALLOT_ACCOUNT     whose plan the agent uses, as the fleet calls it;
//                     without it ADJUTANT_ACCOUNT
//   ALLOT_PROJECT     the project; without it the name of the workspace's
//                     origin remote, then of the workspace folder
//   ALLOT_MACHINE     this machine's name. With a certificate it may be left
//                     out: the hub reads it in the certificate (and refuses
//                     another). With ALLOT_TOKEN_FILE it is required, and
//                     without it ADJUTANT_AGENT_NAME
//   ADJUTANT_WORKSPACE  the checkout the agent works in (else the current folder)
//   ALLOT_STATE_DIR   where to keep how far it got; without it "allot" in
//                     ADJUTANT_STATE_DIR
struct PushConfig {
    HubAccess hub;
    std::string machine;  // empty: the hub takes the certificate's
    std::string account;
    std::string project;
    std::string stateFolder;
    std::string error;  // what is missing; empty when nothing is
};

[[nodiscard]] PushConfig pushConfig(const Environment &env);
