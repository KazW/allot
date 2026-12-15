#pragma once

#include "domain/project_key_store.h"
#include "domain/workspace_probe.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

// Gives each project path the key it is counted under on every machine:
//   1. the key the agent's environment names (ALLOT_PROJECT) for the folder
//      it runs in, when set;
//   2. else the key of the keyed project it is inside (the nearest), unless it
//      is a repository's root with an origin of its own. A folder
//      that projects are kept in (~/Work) is not a project they are inside of;
//   3. else the name of the repository it is in;
//   4. else, for a checkout in a worktree workspace, the workspace's name;
//   5. else the folder's name.
// A key, once given, is kept (ProjectKeyStore), so a folder that is gone
// keeps the name it had while it was there. A key that rests on a git lookup
// that failed is not kept: the path stands in for it until a later lookup gives
// the right one.
class ProjectKeys {
  public:
    // A key named for a folder (and everything in it) by the environment.
    struct Named {
        std::string directory, key;
    };

    ProjectKeys(const WorkspaceProbe &workspaces, ProjectKeyStore &store, Named named = {})
        : m_workspaces(workspaces), m_store(store), m_named(std::move(named)) {}

    // The key a path would get now, from the rule above, given the keys kept
    // so far. Something that isn't an absolute path is a key already.
    [[nodiscard]] std::string keyFor(const std::string &path) const { return resolve(path, m_store.projectKeys()).key; }
    // The key a path is counted under: the one it was given, else the one it
    // gets now (which is kept). When it can't be kept, the path itself, which
    // is what its usage is still counted under.
    [[nodiscard]] std::string of(const std::string &path);
    // Keys the paths given that have none yet, parents before what is in them
    // (stored first, so what is inside follows the key kept for them); returns
    // how many keys it stored.
    int keyPaths(std::vector<std::string> paths);
    // Keys every path that usage was recorded under and that has none yet.
    int keyAll() { return keyPaths(m_store.unkeyedProjects()); }
    // Once, or again when asked to: gives paths that were keyed by a folder of projects above them (as
    // versions 0.16 to 0.20 did) the keys they should have. False when it has
    // to be tried again: git couldn't be asked, or the keys not stored.
    [[nodiscard]] bool repair(bool again = false);
    // Every keyed path and its key.
    [[nodiscard]] std::map<std::string, std::string> all() const { return m_store.projectKeys(); }

  private:
    struct Resolved {
        std::string key;
        bool keep = true;  // false: it rests on a git lookup that failed
    };
    // The key of the nearest keyed project that holds the path; empty when
    // there is none.
    [[nodiscard]] Resolved inherited(const std::string &path, const std::map<std::string, std::string> &keys) const;
    [[nodiscard]] Resolved resolve(const std::string &path, const std::map<std::string, std::string> &keys) const;
    // The keys a batch knows of, those it gave and hasn't stored, and how
    // many it has stored.
    struct Batch {
        std::map<std::string, std::string> keys, pending;
        int stored = 0;
    };
    // Stores what the batch gave and reads back the keys that were kept;
    // false when they couldn't be stored.
    [[nodiscard]] bool store(Batch &batch);

    const WorkspaceProbe &m_workspaces;
    ProjectKeyStore &m_store;
    Named m_named;
};
