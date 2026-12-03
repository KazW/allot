#include "app/projectnames.h"

#include <string>

namespace {
// What follows the last "/" (all of it when there is none).
std::string leafOf(const std::string &path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
}

// A worktree workspace (a bare repo in <name>/.repo, as mkws makes, or
// <name>/.bare) puts every checkout in a folder named after its branch, so
// "master" alone says nothing: name it "<name>/master".
std::string ProjectNames::displayName(const std::string &path) const {
    const std::size_t slash = path.rfind('/');
    std::string leaf = leafOf(path);
    std::string parent;
    if (slash == 0)
        parent = "/";
    else if (slash != std::string::npos)
        parent = path.substr(0, slash);
    if (!parent.empty() && m_workspaces.holdsCheckouts(parent))
        return leafOf(parent) + "/" + leaf;
    return leaf;
}
