#pragma once

#include "infra/curl/hubclient.h"

#include <functional>
#include <string>

// What allot-push is told through its environment. Names and paths only: no
// variable holds a secret.
//   ALLOT_HUB_URL     the hub; required
//   ALLOT_CLIENT_CERT, ALLOT_CLIENT_KEY, ALLOT_CA_CERT
//                     PEM files for mTLS; without them ADJUTANT_TLS_CERT,
//                     ADJUTANT_TLS_KEY and ADJUTANT_TLS_CA
//   ALLOT_TOKEN_FILE  a file with an alk_ key, to use instead of a certificate
//   ALLOT_ACCOUNT     whose plan the agent uses, as the fleet calls it
//   ALLOT_PROJECT     the project; without it the name of the workspace's
//                     origin remote, then of the workspace folder
//   ALLOT_MACHINE     this machine's name; without it ADJUTANT_AGENT_NAME
//   ADJUTANT_WORKSPACE  the checkout the agent works in (else the current folder)
//   ALLOT_STATE_DIR   where to keep how far it got; without it "allot" in
//                     ADJUTANT_STATE_DIR
struct PushConfig {
    HubAccess hub;
    std::string machine;
    std::string account;
    std::string project;
    std::string stateFolder;
    std::string error;  // what is missing; empty when nothing is
};

// A variable's value; empty when it isn't set.
using Environment = std::function<std::string(const std::string &name)>;

[[nodiscard]] PushConfig pushConfig(const Environment &env);
