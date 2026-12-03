#pragma once

#include "domain/workspace_probe.h"

#include <string>

// What a project is called when nobody named it.
class ProjectNames {
  public:
    explicit ProjectNames(const WorkspaceProbe &workspaces) : m_workspaces(workspaces) {}

    // The folder's name, or for a checkout in a worktree workspace "<name>/<folder>".
    [[nodiscard]] std::string displayName(const std::string &path) const;

  private:
    const WorkspaceProbe &m_workspaces;
};
