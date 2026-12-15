#pragma once

#include <map>
#include <string>
#include <vector>

// Which project key each project path is counted under. A path is what this
// machine knows a project by (its folder); a key is what every machine knows
// it by (its repository's name), so usage from anywhere adds up under one
// project. A path is keyed once, while its folder is there to look at, and
// keeps its key after the folder is gone.
class ProjectKeyStore {
  public:
    ProjectKeyStore() = default;
    ProjectKeyStore(const ProjectKeyStore &) = delete;
    ProjectKeyStore &operator=(const ProjectKeyStore &) = delete;
    ProjectKeyStore(ProjectKeyStore &&) = delete;
    ProjectKeyStore &operator=(ProjectKeyStore &&) = delete;
    virtual ~ProjectKeyStore() = default;
    // Every keyed path and its key.
    [[nodiscard]] virtual std::map<std::string, std::string> projectKeys() const = 0;
    // The project paths that usage was recorded under and that have no key yet.
    [[nodiscard]] virtual std::vector<std::string> unkeyedProjects() const = 0;
    // Keys the paths given (a path keyed already keeps its key). The shares
    // worked out under the old names are forgotten in the same step, so
    // reports rebuild them under the keys. False when nothing could be stored.
    [[nodiscard]] virtual bool addProjectKeys(const std::map<std::string, std::string> &keys) = 0;
    // Whether the keys were gone over once for ones a folder of projects handed
    // down (ProjectKeys::repair).
    [[nodiscard]] virtual bool projectKeysRepaired() const = 0;
    // Gives paths that have a key another one, and notes that the keys were
    // gone over, in one step. The shares are forgotten as when keys are added.
    [[nodiscard]] virtual bool repairProjectKeys(const std::map<std::string, std::string> &keys) = 0;
};
