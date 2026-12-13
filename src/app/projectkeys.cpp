#include "app/projectkeys.h"

#include "domain/contract.h"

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
}  // namespace

std::string ProjectKeys::keyFor(const std::string &path) const {
    if (path.empty() || path.front() != '/')
        return path;
    if (!m_named.key.empty() && within(path, m_named.directory))
        return m_named.key;
    std::string key = m_workspaces.repositoryName(path);
    if (key.empty()) {
        const std::string parent = parentOf(path);
        key = !parent.empty() && m_workspaces.holdsCheckouts(parent) ? leafOf(parent) : leafOf(path);
    }
    // The root has no name of its own: it keeps its path.
    if (key.empty())
        key = path;
    // Every path is counted under something.
    ALLOT_EXPECT(!key.empty());
    return key;
}

std::string ProjectKeys::of(const std::string &path) {
    if (path.empty() || path.front() != '/')
        return path;
    const std::map<std::string, std::string> keys = m_store.projectKeys();
    if (const auto found = keys.find(path); found != keys.end())
        return found->second;
    // A folder inside a keyed project is that project (the longest such wins),
    // unless the environment names it, or it is a repository of its own.
    std::string key;
    std::size_t longest = 0;
    for (const auto &[known, itsKey] : keys)
        if (known.size() > longest && known != "/" && within(path, known)) {
            key = itsKey;
            longest = known.size();
        }
    const bool named = !m_named.key.empty() && within(path, m_named.directory);
    if (key.empty() || named || !m_workspaces.repositoryName(path).empty())
        key = keyFor(path);
    // Every path is counted under something, and never under a path.
    ALLOT_EXPECT(!key.empty() && (key.front() != '/' || key == path));
    // Unkept when the store fails: the path is keyed again next time.
    static_cast<void>(m_store.addProjectKeys({{path, key}}));
    return key;
}

int ProjectKeys::keyAll() {
    std::map<std::string, std::string> keys;
    for (const std::string &path : m_store.unkeyedProjects())
        if (!path.empty() && path.front() == '/')
            keys.insert_or_assign(path, keyFor(path));
    if (keys.empty() || !m_store.addProjectKeys(keys))
        return 0;
    return static_cast<int>(keys.size());
}
