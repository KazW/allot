#include "infra/curl/hubclient.h"

#include "infra/curl/transfer.h"
#include "infra/plain/hubwire.h"

#include <chrono>
#include <cstddef>
#include <string>

namespace {
// The hub's answers are a line or two; more than this isn't one.
constexpr std::size_t MostAnswer = std::size_t{64} * 1024;
// Less than this left isn't worth starting a request in: it would be cut off.
constexpr std::chrono::milliseconds MinRequestTime{2000};
// A request that had less than this and timed out was cut off by the deadline,
// which says nothing about the hub.
constexpr std::chrono::milliseconds FullRequestTimeout{10000};
constexpr const char *OutOfTime = "Out of time; the rest goes with the next push";
}  // namespace

Outcome CurlHubClient::send(const IngestBatch &batch) {
    const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(m_deadline - std::chrono::steady_clock::now());
    if (left < MinRequestTime)
        return Outcome::failure(OutOfTime);
    const std::string body = Plain::pushText(batch);
    const HubAnswer answer = hubRequest(m_access, {"/v1/ingest", &body, left, MostAnswer});
    if (answer.status == 0 && answer.timedOut && left < FullRequestTimeout)
        return Outcome::failure(OutOfTime);
    if (answer.status == 0)
        return Outcome::failure(answer.error);
    return Plain::pushOutcome(answer.status, answer.body, !batch.limits.empty());
}
