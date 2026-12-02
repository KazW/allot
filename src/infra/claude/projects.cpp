#include "infra/claude/projects.h"

#include "infra/claude/scanner.h"
#include "qtstd.h"

std::string ClaudeProjects::canonical(const std::string &directory) const {
    return toStd(Scanner::canonicalProject(toQt(directory)));
}
