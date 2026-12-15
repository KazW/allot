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
        return path;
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
    // Parents first, so what is inside them inherits their keys.
    std::sort(paths.begin(), paths.end(), [](const std::string &a, const std::string &b) {
        return a.size() != b.size() ? a.size() < b.size() : a < b;
    });
    Batch batch{m_store.projectKeys(), {}, 0};
    for (const std::string &path : paths) {
        // A parent keyed in this batch is stored before what is inside it:
        // another process may have keyed it first, and the inside follows
        // the key that was stored, not the one this batch gave.
        const bool holdsIt = std::any_of(batch.pending.begin(), batch.pending.end(),
                                         [&path](const auto &entry) { return within(path, entry.first); });
        if (holdsIt && !store(batch))
            return batch.stored;
        if (!isPath(path) || batch.keys.count(path) > 0)
            continue;
        const Resolved resolved = resolve(path, batch.keys);
        if (!resolved.keep)
            continue;
        batch.keys.insert_or_assign(path, resolved.key);
        batch.pending.insert_or_assign(path, resolved.key);
    }
    static_cast<void>(store(batch));
    // Every path keyed now is one that had no key.
    ALLOT_EXPECT(static_cast<std::size_t>(batch.stored) <= paths.size());
    return batch.stored;
}

bool ProjectKeys::store(Batch &batch) {
    if (batch.pending.empty())
        return true;
    if (!m_store.addProjectKeys(batch.pending))
        return false;
    batch.stored += static_cast<int>(batch.pending.size());
    batch.pending.clear();
    // What another process kept first is what the rest is keyed against.
    batch.keys = m_store.projectKeys();
    ALLOT_EXPECT(batch.pending.empty());
    return true;
}
