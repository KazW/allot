#include "push/config.h"

#include "infra/plain/files.h"
#include "infra/plain/gitorigin.h"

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

std::string_view missingFrom(const PushConfig &config) {
    if (const std::string_view problem = hubAccessProblem(config.hub); !problem.empty())
        return problem;
    if (config.machine.empty())
        return "set ALLOT_MACHINE to this machine's name";
    if (config.project.empty())
        return "set ALLOT_PROJECT to the project's name";
    return config.stateFolder.empty() ? "set ALLOT_STATE_DIR to a folder that lasts" : "";
}
}  // namespace

PushConfig pushConfig(const Environment &env) {
    PushConfig config;
    config.hub = hubAccessOf(env);
    config.machine = env("ALLOT_MACHINE").empty() ? env("ADJUTANT_AGENT_NAME") : env("ALLOT_MACHINE");
    config.account = env("ALLOT_ACCOUNT").empty() ? env("ADJUTANT_ACCOUNT") : env("ALLOT_ACCOUNT");
    config.project = projectOf(env);
    config.stateFolder = env("ALLOT_STATE_DIR");
    if (config.stateFolder.empty() && !env("ADJUTANT_STATE_DIR").empty())
        config.stateFolder = env("ADJUTANT_STATE_DIR") + "/allot";
    config.error = missingFrom(config);
    return config;
}
