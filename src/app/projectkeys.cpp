#include "app/projectkeys.h"

#include "domain/contract.h"

#include <algorithm>
#include <map>
#include <optional>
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

// The keyed folders that hold the path, nearest first (not the path itself,
// nor the root).
std::vector<std::string> keyedAbove(const std::string &path, const std::map<std::string, std::string> &keys) {
    std::vector<std::string> above;
    for (std::string folder = parentOf(path); !folder.empty(); folder = parentOf(folder))
        if (const auto found = keys.find(folder); found != keys.end() && !found->second.empty())
            above.push_back(folder);
    ALLOT_EXPECT(std::all_of(above.begin(), above.end(),
                             [&path](const std::string &folder) { return folder != path && within(path, folder); }));
    return above;
}
}  // namespace

ProjectKeys::Resolved ProjectKeys::inherited(const std::string &path,
                                             const std::map<std::string, std::string> &keys) const {
    // A key is already a name: only a path is inside something.
    ALLOT_EXPECT(isPath(path));
    for (const std::string &folder : keyedAbove(path, keys)) {
        const std::optional<bool> holder = m_workspaces.holdsProjects(folder);
        if (!holder)
            return {{}, false};
        if (!*holder)
            return {keys.at(folder)};
    }
    return {};
}

ProjectKeys::Resolved ProjectKeys::resolve(const std::string &path,
                                           const std::map<std::string, std::string> &keys) const {
    if (!isPath(path))
        return {path};
    if (!m_named.key.empty() && within(path, m_named.directory))
        return {m_named.key};
    const WorkspaceProbe::Repository repo = m_workspaces.repository(path);
    // A repository of its own, nested in a keyed project, keeps its own name.
    const bool ownRepository = repo.root == path && !repo.name.empty();
    if (ownRepository)
        return {repo.name};
    const Resolved above = inherited(path, keys);
    if (!above.key.empty())
        return {above.key, !repo.failed};
    if (!repo.name.empty())
        return {repo.name, above.keep};
    const std::string parent = parentOf(path);
    std::string key = !parent.empty() && m_workspaces.holdsCheckouts(parent) ? leafOf(parent) : leafOf(path);
    // The root has no name of its own: it keeps its path.
    if (key.empty())
        key = path;
    // Every path is counted under something.
    ALLOT_EXPECT(!key.empty());
    return {key, !repo.failed && above.keep};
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

bool ProjectKeys::repair(bool again) {
    if (!again && m_store.projectKeysRepaired())
        return true;
    const std::map<std::string, std::string> before = m_store.projectKeys();
    // What has the key of a folder of projects above it got it from there,
    // when that is the folder's own name: another one was named for both.
    std::map<std::string, std::string> keys = before;
    std::vector<std::string> suspects;
    for (const auto &[path, key] : before)
        for (const std::string &folder : keyedAbove(path, before)) {
            if (before.at(folder) != key || key != leafOf(folder))
                continue;
            const std::optional<bool> holder = m_workspaces.holdsProjects(folder);
            if (!holder)
                return false;
            if (*holder) {
                suspects.push_back(path);
                keys.erase(path);
                break;
            }
        }
    // Parents first, as when they were keyed.
    std::sort(suspects.begin(), suspects.end(), [](const std::string &a, const std::string &b) {
        return a.size() != b.size() ? a.size() < b.size() : a < b;
    });
    std::map<std::string, std::string> repaired;
    for (const std::string &path : suspects) {
        const Resolved resolved = resolve(path, keys);
        if (!resolved.keep)
            return false;
        keys.insert_or_assign(path, resolved.key);
        if (resolved.key != before.at(path))
            repaired.insert_or_assign(path, resolved.key);
    }
    // A path is suspect once, however many folders above it are keyed.
    ALLOT_EXPECT(std::adjacent_find(suspects.begin(), suspects.end()) == suspects.end());
    // No path is lost, and only suspects change.
    ALLOT_EXPECT(keys.size() == before.size());
    ALLOT_EXPECT(repaired.size() <= suspects.size());
    return m_store.repairProjectKeys(repaired);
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
