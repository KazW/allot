#pragma once

#include "domain/workspace_probe.h"

// A worktree workspace is a bare repo in <name>/.repo, as mkws makes, or
// <name>/.bare, with every checkout beside it.
class GitWorkspace : public WorkspaceProbe {
  public:
    [[nodiscard]] bool holdsCheckouts(const std::string &directory) const override;
};
