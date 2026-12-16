#include "infra/claude/projects.h"

#include "infra/claude/scanner.h"

std::string ClaudeProjects::canonical(const std::string &directory) const {
    return Scanner::canonicalProject(directory);
}
