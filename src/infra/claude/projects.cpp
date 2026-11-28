#include "infra/claude/projects.h"

#include "infra/claude/scanner.h"

QString ClaudeProjects::canonical(const QString &directory) const { return Scanner::canonicalProject(directory); }
