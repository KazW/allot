#include "infra/curl/hubaccess.h"

#include "infra/plain/text.h"

#include <charconv>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

namespace {
// Whether an address is this machine's own, the one place http is safe for: a
// port and nothing more, since "127.0.0.1:x@host" goes to the host.
bool onThisMachine(std::string_view url) {
    constexpr std::string_view Start = "http://127.0.0.1:";
    if (!Plain::startsWith(url, Start))
        return false;
    const std::string_view rest = url.substr(Start.size());
    const std::string port(rest.substr(0, rest.find('/')));
    int number = 0;
    const char *last = std::next(port.data(), static_cast<std::ptrdiff_t>(port.size()));
    const auto [end, error] = std::from_chars(port.data(), last, number);
    return error == std::errc() && end == last && number > 0 && number <= 65535;
}
}  // namespace

HubAccess hubAccessOf(const Environment &env) {
    HubAccess hub;
    hub.url = env("ALLOT_HUB_URL");
    while (Plain::endsWith(hub.url, "/"))
        hub.url.pop_back();
    const auto either = [&env](const char *own, const char *shared) {
        const std::string given = env(own);
        return given.empty() ? env(shared) : given;
    };
    hub.caFile = either("ALLOT_CA_CERT", "ADJUTANT_TLS_CA");
    hub.tokenFile = env("ALLOT_TOKEN_FILE");
    // One proof of who is asking: a key is there because certificates aren't in use.
    if (hub.tokenFile.empty()) {
        hub.certFile = either("ALLOT_CLIENT_CERT", "ADJUTANT_TLS_CERT");
        hub.keyFile = either("ALLOT_CLIENT_KEY", "ADJUTANT_TLS_KEY");
    }
    return hub;
}

std::string_view hubAccessProblem(const HubAccess &hub) {
    if (hub.url.empty())
        return "set ALLOT_HUB_URL to the hub's address";
    if (!Plain::startsWith(hub.url, "https://") && !onThisMachine(hub.url))
        return "ALLOT_HUB_URL must start with https://";
    if (hub.tokenFile.empty() && (hub.certFile.empty() || hub.keyFile.empty()))
        return "set ALLOT_CLIENT_CERT and ALLOT_CLIENT_KEY (or ALLOT_TOKEN_FILE)";
    return {};
}
