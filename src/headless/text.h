#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// How the headless allot shows what the hub says: the same text and JSON as
// the desktop allot's `status --fleet`, `accounts --fleet` and `hub pools`.
namespace Headless {
// ms since epoch as UTC ISO 8601, to the second ("2026-12-18T13:32:02Z").
[[nodiscard]] std::string isoTime(std::int64_t ms);

// The windows of a /v1/status payload, a line each, and with `all` the
// projects' share of the primary window. Without windows, always show token totals.
[[nodiscard]] std::string statusText(std::string_view payload, bool all);

// The pools of a /v1/pools payload, a line each, the recommended one starred.
[[nodiscard]] std::string poolsText(std::string_view payload);

// The banner over a fleet's text: whose it is, and whether it is an older answer.
[[nodiscard]] std::string bannerText(const std::string &what, bool stale, std::int64_t fetchedAt,
                                     const std::string &reason);

// A JSON object with the fleet's freshness added: "fleet", "stale",
// "fetchedAt" and, when stale, "staleReason". Text that isn't an object is
// returned as it is.
[[nodiscard]] std::string withFreshness(std::string_view object, bool stale, std::int64_t fetchedAt,
                                        const std::string &reason);

// The JSON of a provider's accounts, `active` marked, without the freshness.
[[nodiscard]] std::string accountsJson(const std::vector<std::string> &accounts, const std::string &active);

// {"ok": false, "error": message}
[[nodiscard]] std::string errorJson(const std::string &message);
}
