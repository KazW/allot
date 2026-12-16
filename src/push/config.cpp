#include "push/config.h"

#include "infra/plain/files.h"
#include "infra/plain/gitorigin.h"
#include "infra/plain/text.h"

#include <string>
#include <string_view>

namespace {
std::string projectOf(const Environment &env) {
    if (const std::string given = env("ALLOT_PROJECT"); !given.empty())
        return given;
    const std::string workspace =
        Plain::absolutePath(env("ADJUTANT_WORKSPACE").empty() ? "." : env("ADJUTANT_WORKSPACE"));
    const std::string origin = Plain::originName(workspace);
    return origin.empty() ? workspace.substr(workspace.rfind('/') + 1) : origin;
}

HubAccess accessOf(const Environment &env) {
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

std::string_view missingFrom(const PushConfig &config) {
    if (config.hub.url.empty())
        return "set ALLOT_HUB_URL to the hub's address";
    if (!Plain::startsWith(config.hub.url, "https://") && !Plain::startsWith(config.hub.url, "http://127.0.0.1:"))
        return "ALLOT_HUB_URL must start with https://";
    if (config.hub.tokenFile.empty() && (config.hub.certFile.empty() || config.hub.keyFile.empty()))
        return "set ALLOT_CLIENT_CERT and ALLOT_CLIENT_KEY (or ALLOT_TOKEN_FILE)";
    if (config.machine.empty())
        return "set ALLOT_MACHINE to this machine's name";
    if (config.project.empty())
        return "set ALLOT_PROJECT to the project's name";
    return config.stateFolder.empty() ? "set ALLOT_STATE_DIR to a folder that lasts" : "";
}
}  // namespace

PushConfig pushConfig(const Environment &env) {
    PushConfig config;
    config.hub = accessOf(env);
    config.machine = env("ALLOT_MACHINE").empty() ? env("ADJUTANT_AGENT_NAME") : env("ALLOT_MACHINE");
    config.account = env("ALLOT_ACCOUNT");
    config.project = projectOf(env);
    config.stateFolder = env("ALLOT_STATE_DIR");
    if (config.stateFolder.empty() && !env("ADJUTANT_STATE_DIR").empty())
        config.stateFolder = env("ADJUTANT_STATE_DIR") + "/allot";
    config.error = missingFrom(config);
    return config;
}
