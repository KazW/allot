#pragma once

#include "domain/usage_attribution.h"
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

// The run every transcript in the agent's folders is of, or empty when that
// isn't certain. The environment names the run that calls allot-push, not the
// one that wrote a transcript, so it counts only when whoever set it up vouches
// that the folders hold this one run:
//   ALLOT_SINGLE_RUN    exactly "1" for that; anything else is no
//   FLOW_WORKER_RUN_ID  the run; without it there is none to name
// Then it also has ADJUTANT_AGENT_ID, ADJUTANT_RUNTIME, FLOW_TEAM_ID,
// FLOW_PROJECT_ID, FLOW_INSTANCE_ID and FLOW_WORK_ITEM_ID, where set. Never a
// turn: a transcript doesn't say which of Adjutant's turns it is.
[[nodiscard]] UsageAttribution singleRun(const Environment &env);
