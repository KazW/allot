#include "push/config.h"

#include "infra/plain/files.h"
#include "infra/plain/gitorigin.h"

#include <string>

namespace {
std::string projectOf(const Environment &env) {
    if (const std::string given = env("ALLOT_PROJECT"); !given.empty())
        return given;
    const std::string workspace =
        Plain::absolutePath(env("ADJUTANT_WORKSPACE").empty() ? "." : env("ADJUTANT_WORKSPACE"));
    const std::string origin = Plain::originName(workspace);
    return origin.empty() ? workspace.substr(workspace.rfind('/') + 1) : origin;
}

std::string missingFrom(const PushConfig &config) {
    if (const std::string problem = hubAccessProblem(config.hub); !problem.empty())
        return problem;
    // With a certificate the hub reads the machine's name in it.
    if (config.machine.empty() && !config.hub.tokenFile.empty())
        return "set ALLOT_MACHINE to this machine's name";
    if (config.project.empty())
        return "set ALLOT_PROJECT to the project's name";
    return config.stateFolder.empty() ? "set ALLOT_STATE_DIR to a folder that lasts" : "";
}
}  // namespace

PushConfig pushConfig(const Environment &env) {
    PushConfig config;
    config.hub = hubAccessOf(env);
    config.machine = env("ALLOT_MACHINE");
    // Adjutant's name for the agent stands in only with a key: with a
    // certificate the hub knows the machine, and that name may not be it.
    if (config.machine.empty() && !config.hub.tokenFile.empty())
        config.machine = env("ADJUTANT_AGENT_NAME");
    config.account = env("ALLOT_ACCOUNT").empty() ? env("ADJUTANT_ACCOUNT") : env("ALLOT_ACCOUNT");
    config.project = projectOf(env);
    if (config.project.empty() && !env("ADJUTANT_STATE_DIR").empty())
        config.project = "unknown";
    config.stateFolder = env("ALLOT_STATE_DIR");
    if (config.stateFolder.empty() && !env("ADJUTANT_STATE_DIR").empty())
        config.stateFolder = env("ADJUTANT_STATE_DIR") + "/allot";
    config.error = missingFrom(config);
    return config;
}

UsageAttribution singleRun(const Environment &env) {
    UsageAttribution run;
    run.agentId = env("ADJUTANT_AGENT_ID");
    run.flowWorkerRunId = env("FLOW_WORKER_RUN_ID");
    const bool worker = !run.flowWorkerRunId.empty();
    if (worker ? env("ALLOT_SINGLE_RUN") != "1" : run.agentId.empty())
        return {};
    run.runtime = env("ADJUTANT_RUNTIME");
    // The hook's short name for what Adjutant's events call adjutant-acp.
    if (run.runtime == "acp")
        run.runtime = "adjutant-acp";
    // Outside a worker run, any Flow names left in the environment are not
    // those of the transcripts.
    if (!worker)
        return run;
    run.flowTeamId = env("FLOW_TEAM_ID");
    run.flowProjectId = env("FLOW_PROJECT_ID");
    run.flowInstanceId = env("FLOW_INSTANCE_ID");
    run.flowWorkItemId = env("FLOW_WORK_ITEM_ID");
    return run;
}
