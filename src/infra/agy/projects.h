#pragma once

#include "domain/project_resolver.h"

#include <QString>

// agy has no worktree convention of its own: a directory is its own project.
// What it records are file:// URIs, so those are turned into paths first.
class AgyProjects : public ProjectResolver {
  public:
    [[nodiscard]] std::string canonical(const std::string &directory) const override;
    // A file:// URI or a path as a clean absolute path, without a trailing
    // slash; empty when it is neither.
    static QString pathOf(const QString &uriOrPath);
};
