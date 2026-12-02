#pragma once

#include "domain/reading.h"
#include "domain/report.h"

#include <optional>
#include <string>
#include <vector>

// What the agent tells allot about a running session when it calls the hook or
// the status line.
struct SessionEvent {
    std::string session;
    std::string transcript;                // the session's transcript file, when it says
    std::vector<std::string> directories;  // where the session works, most exact first
    std::vector<Reading> readings;  // what the plan's limits were, from the agent's last response; ts and account unset
};

// The report a session's call is answered from, and the project it works in.
struct SessionView {
    Report report;
    std::optional<ProjectUsage> project;  // empty when allot knows no project there
};
