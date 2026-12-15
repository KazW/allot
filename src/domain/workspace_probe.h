#pragma once

#include <optional>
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
    // Whether a folder is one that projects are kept in (~/Work, the home
    // folder): in no repository and no workspace itself, with some inside. A
    // plain folder without any is a project, and so is what is inside it.
    // False when it is gone; none when git couldn't be asked.
    [[nodiscard]] virtual std::optional<bool> holdsProjects(const std::string &directory) const = 0;
};
