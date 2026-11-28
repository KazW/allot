#pragma once

#include "domain/project_resolver.h"

// Claude Code's worktrees (<project>/.claude/worktrees/x) are charged to the
// project they belong to.
class ClaudeProjects : public ProjectResolver {
  public:
    [[nodiscard]] QString canonical(const QString &directory) const override;
};
