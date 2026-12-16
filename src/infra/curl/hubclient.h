#pragma once

#include "domain/push_outbox.h"

#include <chrono>
#include <string>
#include <utility>

// Where the hub is and how to prove who is asking, as paths: the files are
// opened here or by libcurl, and what is in them goes nowhere else.
struct HubAccess {
    std::string url;       // "https://allot.example:1234"
    std::string caFile;    // what to trust instead of the system's authorities; may be empty
    std::string certFile;  // a client certificate and its key, or neither
    std::string keyFile;
    std::string tokenFile;  // holds an alk_ key to send; may be empty
};

// Sends pushes with libcurl, for the program that has no Qt. Every send has
// to be over by the deadline, however many there are.
class CurlHubClient : public HubClient {
  public:
    using Time = std::chrono::steady_clock::time_point;

    CurlHubClient(HubAccess access, Time deadline) : m_access(std::move(access)), m_deadline(deadline) {}
    Outcome send(const IngestBatch &batch) override;

  private:
    HubAccess m_access;
    Time m_deadline;
};
