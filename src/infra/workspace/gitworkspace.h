#pragma once

#include "domain/workspace_probe.h"

#include <QString>

// A worktree workspace is a bare repo in <name>/.repo, as mkws makes, or
// <name>/.bare, with every checkout beside it.
class GitWorkspace : public WorkspaceProbe {
  public:
    [[nodiscard]] bool holdsCheckouts(const std::string &directory) const override;
    // Asks git for the folder's repository and its origin remote's URL.
    [[nodiscard]] Repository repository(const std::string &directory) const override;
    [[nodiscard]] std::optional<bool> holdsProjects(const std::string &directory) const override;
    // The repository's name in a remote URL: what follows the last "/" or
    // ":", without ".git" ("host:me/allot.git" and
    // "https://host/me/allot/" are both "allot"); empty when there is none.
    static QString nameInUrl(const QString &url);
};
