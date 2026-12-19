#pragma once

#include "infra/curl/hubaccess.h"

#include <chrono>
#include <cstddef>
#include <string>

// One request to the hub with libcurl, for the programs that have no Qt.
struct HubRequest {
    std::string path;                     // "/v1/pools", with any query already encoded
    const std::string *body = nullptr;    // POSTed as JSON when set; a GET when not
    std::chrono::milliseconds timeout{};  // for the whole request; must be more than 0
    std::size_t most = 0;                 // the largest answer to take; more fails the request
};

struct HubAnswer {
    long status = 0;        // the HTTP status; 0 when there was no answer
    std::string body;       // what the hub sent
    std::string error;      // why there was no answer, when status is 0
    bool timedOut = false;  // there was none because the request ran out of time
};

[[nodiscard]] HubAnswer hubRequest(const HubAccess &access, const HubRequest &request);

// Text for a URL's query: what isn't a letter, a digit or one of -._~ as %XX.
[[nodiscard]] std::string percentEncoded(const std::string &text);
