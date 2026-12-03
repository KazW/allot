#pragma once

#include <string>

// Looks at how a project's folder sits among its neighbours.
class WorkspaceProbe {
  public:
    WorkspaceProbe() = default;
    WorkspaceProbe(const WorkspaceProbe &) = delete;
    WorkspaceProbe &operator=(const WorkspaceProbe &) = delete;
    WorkspaceProbe(WorkspaceProbe &&) = delete;
    WorkspaceProbe &operator=(WorkspaceProbe &&) = delete;
    virtual ~WorkspaceProbe() = default;
    // Whether a folder is a workspace of worktrees: it holds a bare
    // repository, so each of its subfolders is a checkout named after its
    // branch.
    [[nodiscard]] virtual bool holdsCheckouts(const std::string &directory) const = 0;
};
