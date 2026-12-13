#pragma once

#include "domain/workspace_probe.h"

#include <QString>

// A worktree workspace is a bare repo in <name>/.repo, as mkws makes, or
// <name>/.bare, with every checkout beside it.
class GitWorkspace : public WorkspaceProbe {
  public:
    [[nodiscard]] bool holdsCheckouts(const std::string &directory) const override;
    // Asks git for the origin remote's URL (with a short timeout, so a hung
    // git never holds up a hook).
    [[nodiscard]] std::string repositoryName(const std::string &directory) const override;
    // The repository's name in a remote URL: what follows the last "/" or
    // ":", without ".git" ("host:me/allot.git" and
    // "https://host/me/allot/" are both "allot"); empty when there is none.
    static QString nameInUrl(const QString &url);
};
