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

// Whose every transcript in the agent's folders is, or empty when that isn't
// certain. The environment names the agent and run that call allot-push, not
// those that wrote a transcript. FLOW_WORKER_RUN_ID decides what counts:
//   unset  a machine that lasts, whose folders are its one agent's:
//          ADJUTANT_AGENT_ID and ADJUTANT_RUNTIME, and nothing of Flow's even
//          where set. Without an agent, empty.
//   set    a Flow worker, whose folders other workers may share: empty unless
//          ALLOT_SINGLE_RUN is exactly "1", by which whoever set it up vouches
//          that they hold this one run. Then the run, with ADJUTANT_AGENT_ID,
//          ADJUTANT_RUNTIME, FLOW_TEAM_ID, FLOW_PROJECT_ID, FLOW_INSTANCE_ID
//          and FLOW_WORK_ITEM_ID, where set.
// Never a turn: a transcript doesn't say which of Adjutant's turns it is.
[[nodiscard]] UsageAttribution singleRun(const Environment &env);
