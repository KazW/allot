#pragma once

#include "domain/fleet.h"
#include "infra/curl/hubaccess.h"

#include <chrono>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What the headless allot reads from a hub: the fleet, and whether the hub
// answers at all.
class HubReader : public FleetSource {
  public:
    // GET /v1/health: Ok when the hub answers that it is well.
    [[nodiscard]] virtual FleetFetch health() = 0;
};

// Reads the hub with libcurl, for the program that has no Qt, waiting at most
// `timeout` for each answer.
class CurlFleetSource : public HubReader {
  public:
    CurlFleetSource(HubAccess access, std::chrono::milliseconds timeout)
        : m_access(std::move(access)), m_timeout(timeout) {}
    FleetFetch health() override;
    FleetFetch pools() override;
    FleetFetch status(const std::string &provider, const std::string &account) override;

  private:
    FleetFetch get(const std::string &pathAndQuery);
    HubAccess m_access;
    std::chrono::milliseconds m_timeout;
};

// The fetch an answer of the hub's is: Ok for a 200 with a JSON object,
// Refused for a 4xx, Unreachable for no answer or any other.
[[nodiscard]] FleetFetch fleetFetchOf(long status, const std::string &body, const std::string &error);

// The pools a /v1/pools payload lists that name both a provider and an account.
[[nodiscard]] std::vector<FleetPoolRef> poolRefsIn(std::string_view payload);
