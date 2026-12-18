#include "infra/curl/fleetclient.h"

#include "infra/curl/transfer.h"
#include "infra/plain/json.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
// A status lists every project and machine of a plan: far more than a push's answer.
constexpr std::size_t MostAnswer = std::size_t{16} * 1024 * 1024;

bool isObject(std::string_view text) {
    const std::size_t start = text.find_first_not_of(" \t\r\n");
    return start != std::string_view::npos && text[start] == '{' && Plain::Json(text).root().exists();
}
}  // namespace

FleetFetch fleetFetchOf(long status, const std::string &body, const std::string &error) {
    if (status == 200 && isObject(body))
        return {FleetFetch::Kind::Ok, body, {}, {}};
    if (status == 0)
        return {FleetFetch::Kind::Unreachable, {}, {}, error};
    const std::string said = isObject(body) ? Plain::Json(body).root()["error"].text() : std::string();
    const std::string why = "The hub answered " + std::to_string(status) + (said.empty() ? "" : ": " + said);
    // A 5xx (or a 200 that isn't JSON) is the hub failing, not refusing.
    const bool refused = status >= 400 && status < 500;
    return {refused ? FleetFetch::Kind::Refused : FleetFetch::Kind::Unreachable, {}, {}, why};
}

std::vector<FleetPoolRef> poolRefsIn(std::string_view payload) {
    std::vector<FleetPoolRef> refs;
    const Plain::Json json(payload);
    for (Plain::JsonValue pool = json.root()["pools"].first(); pool.exists(); pool = pool.next()) {
        FleetPoolRef ref{pool["id"].text(), pool["provider"].text(), pool["account"].text()};
        // A pool that names no provider or account can't be asked for: skipped.
        if (!ref.provider.empty() && !ref.account.empty())
            refs.push_back(std::move(ref));
    }
    return refs;
}

FleetFetch CurlFleetSource::get(const std::string &pathAndQuery) {
    const HubAnswer answer = hubRequest(m_access, {pathAndQuery, nullptr, m_timeout, MostAnswer});
    return fleetFetchOf(answer.status, answer.body, answer.error);
}

FleetFetch CurlFleetSource::health() { return get("/v1/health"); }

FleetFetch CurlFleetSource::pools() {
    FleetFetch fetched = get("/v1/pools");
    if (fetched.kind == FleetFetch::Kind::Ok)
        fetched.pools = poolRefsIn(fetched.payload);
    return fetched;
}

FleetFetch CurlFleetSource::status(const std::string &provider, const std::string &account) {
    return get("/v1/status?provider=" + percentEncoded(provider) + "&account=" + percentEncoded(account));
}
