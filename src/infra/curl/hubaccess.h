#pragma once

#include <functional>
#include <string>
#include <string_view>

// Where the hub is and how to prove who is asking, as paths: the files are
// opened here or by libcurl, and what is in them goes nowhere else.
struct HubAccess {
    std::string url;       // "https://allot.example:1234"
    std::string caFile;    // what to trust instead of the system's authorities; may be empty
    std::string certFile;  // a client certificate and its key, or neither
    std::string keyFile;
    std::string tokenFile;  // holds an alk_ key to send; may be empty
};

// A variable's value; empty when it isn't set.
using Environment = std::function<std::string(const std::string &name)>;

// The hub as the environment names it, the same for allot-push and the
// headless allot:
//   ALLOT_HUB_URL     the hub; required
//   ALLOT_CLIENT_CERT, ALLOT_CLIENT_KEY, ALLOT_CA_CERT
//                     PEM files for mTLS; without them ADJUTANT_TLS_CERT,
//                     ADJUTANT_TLS_KEY and ADJUTANT_TLS_CA
//   ALLOT_TOKEN_FILE  a file with an alk_ key, to use instead of a certificate
[[nodiscard]] HubAccess hubAccessOf(const Environment &env);

// What is missing or wrong in it; empty when nothing is.
[[nodiscard]] std::string_view hubAccessProblem(const HubAccess &hub);
