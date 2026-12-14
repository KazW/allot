#include "app/projectkeys.h"

#include "domain/contract.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {
// What follows the last "/" (all of it when there is none).
std::string leafOf(const std::string &path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// The folder a path is in; empty for the root or a bare name.
std::string parentOf(const std::string &path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos || slash == 0 ? std::string() : path.substr(0, slash);
}

// Whether a path is the folder or inside it.
[[nodiscard]] bool within(const std::string &path, const std::string &folder) {
    if (folder.empty() || path.compare(0, folder.size(), folder) != 0)
        return false;
    return path.size() == folder.size() || path[folder.size()] == '/' || folder == "/";
}

[[nodiscard]] bool isPath(const std::string &path) { return !path.empty() && path.front() == '/'; }

// The key of the nearest keyed folder that holds the path (not the path
// itself, nor the root); empty when there is none.
std::string inheritedKey(const std::string &path, const std::map<std::string, std::string> &keys) {
    std::string key;
    std::size_t longest = 0;
    for (const auto &[known, itsKey] : keys)
        if (known.size() > longest && known != "/" && known != path && within(path, known) && !itsKey.empty()) {
            key = itsKey;
            longest = known.size();
        }
    return key;
}
}  // namespace

ProjectKeys::Resolved ProjectKeys::resolve(const std::string &path,
                                           const std::map<std::string, std::string> &keys) const {
    if (!isPath(path))
        return {path};
    if (!m_named.key.empty() && within(path, m_named.directory))
        return {m_named.key};
    const WorkspaceProbe::Repository repo = m_workspaces.repository(path);
    const std::string inherited = inheritedKey(path, keys);
    // A repository of its own, nested in a keyed project, keeps its own name.
    const bool ownRepository = repo.root == path && !repo.name.empty();
    if (!inherited.empty() && !ownRepository)
        return {inherited, !repo.failed};
    if (!repo.name.empty())
        return {repo.name};
    const std::string parent = parentOf(path);
    std::string key = !parent.empty() && m_workspaces.holdsCheckouts(parent) ? leafOf(parent) : leafOf(path);
    // The root has no name of its own: it keeps its path.
    if (key.empty())
        key = path;
    // Every path is counted under something.
    ALLOT_EXPECT(!key.empty());
    return {key, !repo.failed};
}

std::string ProjectKeys::of(const std::string &path) {
    if (!isPath(path))
        return path;
    const std::map<std::string, std::string> keys = m_store.projectKeys();
    if (const auto found = keys.find(path); found != keys.end())
        return found->second;
    const Resolved resolved = resolve(path, keys);
    if (!resolved.keep)
        return resolved.key;
    // Usage is counted under the path until a key is stored for it.
    if (!m_store.addProjectKeys({{path, resolved.key}}))
        return path;
    // Another process may have keyed it first: the stored key is the one.
    const std::map<std::string, std::string> stored = m_store.projectKeys();
    const auto winner = stored.find(path);
    const std::string key = winner != stored.end() ? winner->second : resolved.key;
    ALLOT_EXPECT(!key.empty());
    return key;
}

int ProjectKeys::keyPaths(std::vector<std::string> paths) {
    std::map<std::string, std::string> keys = m_store.projectKeys();
    // Parents first, so what is inside them inherits their keys.
    std::sort(paths.begin(), paths.end(), [](const std::string &a, const std::string &b) {
        return a.size() != b.size() ? a.size() < b.size() : a < b;
    });
    std::map<std::string, std::string> added;
    for (const std::string &path : paths) {
        if (!isPath(path) || keys.count(path) > 0)
            continue;
        const Resolved resolved = resolve(path, keys);
        if (!resolved.keep)
            continue;
        keys.insert_or_assign(path, resolved.key);
        added.insert_or_assign(path, resolved.key);
    }
    if (added.empty() || !m_store.addProjectKeys(added))
        return 0;
    // Every path keyed now is one that had no key.
    ALLOT_EXPECT(added.size() <= paths.size());
    return static_cast<int>(added.size());
}
