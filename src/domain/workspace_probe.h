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
    // The repository a folder is in, as git sees it.
    struct Repository {
        std::string root;     // its top folder (the folder itself, for a checkout's root); empty: in none
        std::string name;     // the last part of its origin's URL, without ".git"; empty: no origin
        bool failed = false;  // git couldn't be asked (it timed out, or failed): nothing is known
    };
    // Empty (and not failed) when the folder isn't there.
    [[nodiscard]] virtual Repository repository(const std::string &directory) const = 0;
};
