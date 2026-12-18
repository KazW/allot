#pragma once

#include "domain/push_outbox.h"
#include "infra/curl/hubaccess.h"

#include <chrono>
#include <utility>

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
