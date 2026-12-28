#pragma once

#include <string>

// Which agent, runtime and Flow run one record belongs to, as whoever wrote
// the record said (workfort.allot.v1.UsageAttribution). An empty field is
// unknown: it is never guessed. For reports only; it is no part of what makes
// two records the same, and no proof of who sent them.
struct UsageAttribution {
    std::string agentId;
    std::string runtime;  // "adjutant-native" or "adjutant-acp"
    std::string flowTeamId;
    std::string flowProjectId;
    std::string flowInstanceId;
    std::string flowWorkItemId;
    std::string flowWorkerRunId;
    std::string turnId;

    [[nodiscard]] bool empty() const {
        return agentId.empty() && runtime.empty() && flowTeamId.empty() && flowProjectId.empty()
               && flowInstanceId.empty() && flowWorkItemId.empty() && flowWorkerRunId.empty() && turnId.empty();
    }
};
