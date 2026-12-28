#include "domain/report.h"

#include "domain/contract.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

std::string_view WindowState::reserveState() const {
    if (reserve < 0 || current < 0)
        return "none";
    if (current >= reserveLine())
        return "reached";
    return current >= reserveLine() - ReserveWarning ? "near" : "ok";
}

std::string_view WindowUsage::budgetState() const {
    if (budget < 0 || percent < 0)
        return "none";
    if (percent >= budget)
        return "over";
    return percent >= 0.8 * budget ? "near" : "ok";
}

std::string_view WindowUsage::state() const {
    if (reserve == "reached")
        return "over";
    const std::string_view state = budgetState();
    return reserve == "near" && (state == "none" || state == "ok") ? "near" : state;
}

namespace {
// How bad a state is: none, ok, near, over.
int severity(std::string_view state) {
    if (state == "ok")
        return 1;
    if (state == "near")
        return 2;
    return state == "over" ? 3 : 0;
}
}

std::string_view ProjectUsage::state() const {
    std::string_view worst = "none";
    for (const auto &[id, used] : windows) {
        const std::string_view level = used.state();
        // severity() reads an unknown word as "none": the vocabulary is closed.
        ALLOT_EXPECT(level == "none" || level == "ok" || level == "near" || level == "over");
        if (severity(level) > severity(worst))
            worst = level;
    }
    return worst;
}

double ProjectUsage::remaining() const {
    double remaining = -1;
    const auto take = [&](double left) { remaining = remaining < 0 ? left : std::min(remaining, left); };
    for (const auto &[id, u] : windows) {
        if (u.budget >= 0 && u.percent >= 0)
            take(std::max(0.0, u.budget - u.percent));
        if (u.reserveRoom >= 0)
            take(u.reserveRoom);
    }
    // Either nothing was left to measure (-1) or what is left is not below zero.
    ALLOT_EXPECT(remaining == -1 || remaining >= 0);
    return remaining;
}

namespace {
// A budget worth showing the window for: one set for it, or one it follows
// when the window is available (a followed budget on a window the plan hasn't
// reported, or reports at 0% on a plan that dropped it, would only add a
// column of dashes).
[[nodiscard]] bool budgeted(const WindowUsage &u, const WindowState &window) {
    return u.budget >= 0 && (u.budgetFollows.empty() || window.available());
}
}

bool ProjectUsage::lists(const WindowState &window) const {
    const WindowUsage u = usage(window.spec.id);
    if (window.spec.primary || budgeted(u, window))
        return true;
    return window.spec.modelFilter.empty() ? window.shown() : u.tokens.total() > 0;
}

bool ProjectUsage::listsCompactly(const WindowState &window) const {
    const WindowUsage u = usage(window.spec.id);
    if (window.spec.primary || budgeted(u, window))
        return true;
    return window.spec.modelFilter.empty() && window.shown();
}

const WindowState *Report::window(const std::string &id) const {
    const auto found =
        std::find_if(windows.cbegin(), windows.cend(), [&id](const WindowState &w) { return w.spec.id == id; });
    return found != windows.cend() ? &*found : nullptr;
}

const WindowState &Report::primary() const {
    const auto found =
        std::find_if(windows.cbegin(), windows.cend(), [](const WindowState &w) { return w.spec.primary; });
    return found != windows.cend() ? *found : windows.front();
}

bool Report::active(const ProjectUsage &p) const {
    if (p.usage(primary().spec.id).tokens.total() > 0)
        return true;
    // A default budget lists no one: it holds every project, used or not.
    return std::any_of(p.windows.begin(), p.windows.end(),
                       [](const auto &entry) { return entry.second.budget >= 0 && !entry.second.budgetDefault; });
}

std::vector<const WindowState *> Report::shownWindows() const {
    std::vector<const WindowState *> shown;
    for (const WindowState &w : windows)
        if (w.spec.primary || w.shown())
            shown.push_back(&w);
    return shown;
}

namespace {
// A path in its plain form, without touching the file system: separators
// collapsed, "." dropped, ".." resolved where there is a folder to leave (a
// leading one stays), no trailing slash.
std::string cleanPath(const std::string &path) {
    if (path.empty())
        return path;
    const bool absolute = path.front() == '/';
    std::vector<std::string> parts;
    std::size_t at = 0;
    // loop bound: `at` moves past one separator each pass, so it passes path.size() after at most path.size() + 1
    // passes.
    while (at <= path.size()) {
        const std::size_t slash = std::min(path.find('/', at), path.size());
        const std::string part = path.substr(at, slash - at);
        at = slash + 1;
        if (part.empty() || part == ".")
            continue;
        if (part == ".." && !parts.empty() && parts.back() != "..")
            parts.pop_back();
        else
            parts.push_back(part);
    }
    std::string joined;
    for (const std::string &part : parts)
        joined += (joined.empty() ? "" : "/") + part;
    std::string clean = absolute ? "/" + joined : (joined.empty() ? "." : joined);
    // Separators collapsed, and a trailing one only on the root itself.
    ALLOT_EXPECT(clean.find("//") == std::string::npos);
    ALLOT_EXPECT(clean.size() == 1 || clean.back() != '/');
    return clean;
}

[[nodiscard]] bool within(const std::string &dir, const std::string &path) {
    return dir == path
           || (dir.size() > path.size() && dir.compare(0, path.size(), path) == 0 && dir[path.size()] == '/');
}
}

std::set<std::string> pathsAbove(const std::string &directory) {
    std::set<std::string> paths;
    // As it was given and as find() cleans it: a project may cover either.
    for (const std::string &path : {directory, cleanPath(directory)}) {
        for (std::size_t i = 0; i < path.size(); ++i)
            if (path[i] == '/')
                paths.insert(path.substr(0, i));
        paths.insert(path);
    }
    ALLOT_EXPECT(paths.count(directory) == 1);
    ALLOT_EXPECT(paths.size() <= (2 * directory.size()) + 2);
    return paths;
}

const ProjectUsage *Report::find(const std::string &directory) const {
    const std::string dir = cleanPath(directory);
    // Cleaning keeps an empty path empty and never makes one out of a path.
    ALLOT_EXPECT(dir.empty() == directory.empty());
    const ProjectUsage *best = nullptr;
    std::size_t bestLength = 0;
    const auto consider = [&](const std::string &path, const ProjectUsage &p) {
        if (within(dir, path) && (best == nullptr || path.size() > bestLength)) {
            best = &p;
            bestLength = path.size();
        }
    };
    for (const auto &p : projects)
        consider(p.path, p);
    // A merged path is no project of its own any more: the longest match
    // among all paths wins, and a merged one answers with its target.
    for (const auto &[merged, target] : merges)
        for (const auto &p : projects)
            if (p.path == target)
                consider(merged, p);
    // A path matches only when it is the directory or one of its parents.
    ALLOT_EXPECT(bestLength <= dir.size());
    return best;
}
