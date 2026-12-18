#include "infra/curl/hubclient.h"

#include "infra/curl/transfer.h"
#include "infra/plain/hubwire.h"

#include <chrono>
#include <cstddef>
#include <string>

namespace {
// The hub's answers are a line or two; more than this isn't one.
constexpr std::size_t MostAnswer = std::size_t{64} * 1024;
}  // namespace

Outcome CurlHubClient::send(const IngestBatch &batch) {
    const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(m_deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0)
        return Outcome::failure("Out of time; the rest goes with the next push");
    const std::string body = Plain::pushText(batch);
    const HubAnswer answer = hubRequest(m_access, {"/v1/ingest", &body, left, MostAnswer});
    if (answer.status == 0)
        return Outcome::failure(answer.error);
    return Plain::pushOutcome(answer.status, answer.body);
}
