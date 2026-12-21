#include "infra/curl/hubaccess.h"

#include "infra/plain/huburl.h"
#include "infra/plain/text.h"

#include <string>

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

std::string hubAccessProblem(const HubAccess &hub) {
    if (hub.url.empty())
        return "set ALLOT_HUB_URL to the hub's address";
    if (!Plain::safeHubUrl(hub.url))
        return "ALLOT_HUB_URL " + hub.url + " must start with https:// unless the hub is on loopback";
    if (hub.tokenFile.empty() && (hub.certFile.empty() || hub.keyFile.empty()))
        return "set ALLOT_CLIENT_CERT and ALLOT_CLIENT_KEY (or ALLOT_TOKEN_FILE)";
    return {};
}
