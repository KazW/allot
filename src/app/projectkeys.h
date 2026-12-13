#pragma once

#include "domain/project_key_store.h"
#include "domain/workspace_probe.h"

#include <map>
#include <string>
#include <utility>

// Gives each project path the key it is counted under on every machine:
//   1. the key the agent's environment names (ALLOT_PROJECT) for the folder
//      it runs in, when set;
//   2. else the name of the repository the folder is a checkout of;
//   3. else, for a checkout in a worktree workspace, the workspace's name;
//   4. else the folder's name.
// A key, once given, is kept (ProjectKeyStore), so a folder that is gone
// keeps the name it had while it was there.
class ProjectKeys {
  public:
    // A key named for a folder (and everything in it) by the environment.
    struct Named {
        std::string directory, key;
    };

    ProjectKeys(const WorkspaceProbe &workspaces, ProjectKeyStore &store, Named named = {})
        : m_workspaces(workspaces), m_store(store), m_named(std::move(named)) {}

    // The key a path would get now, from the rule above. Something that isn't
    // an absolute path is a key already, and is returned as it is.
    [[nodiscard]] std::string keyFor(const std::string &path) const;
    // The key a path is counted under: the one it was given, else that of the
    // keyed project it is inside, else the one it gets now (which is kept).
    [[nodiscard]] std::string of(const std::string &path);
    // Keys every path that usage was recorded under and that has none yet;
    // returns how many it keyed.
    int keyAll();
    // Every keyed path and its key.
    [[nodiscard]] std::map<std::string, std::string> all() const { return m_store.projectKeys(); }

  private:
    const WorkspaceProbe &m_workspaces;
    ProjectKeyStore &m_store;
    Named m_named;
};
