#pragma once

#include <functional>
#include <memory>
#include <string>

// Where agy's conversations were started, as the scanner asks for it. The
// answer is in a database of agy's (AgySummaries), which the scanner doesn't
// open itself so that it can run where there is no Qt.
class AgyWorkspaces {
  public:
    struct Project {
        std::string path;      // empty when there is no answer
        bool settled = false;  // the chain of parents ends at a root; false when it is broken
    };
    // Makes one for the length of a scan, so each scan sees the database as it is then.
    using Opener = std::function<std::unique_ptr<AgyWorkspaces>()>;

    AgyWorkspaces() = default;
    AgyWorkspaces(const AgyWorkspaces &) = delete;
    AgyWorkspaces &operator=(const AgyWorkspaces &) = delete;
    AgyWorkspaces(AgyWorkspaces &&) = delete;
    AgyWorkspaces &operator=(AgyWorkspaces &&) = delete;
    virtual ~AgyWorkspaces() = default;

    // The directory of the conversation's first workspace root. A subagent's
    // conversation is charged where its root conversation is (the chain of
    // parents, with a visited set and a depth bound). When the chain is
    // broken (a parent has no row yet, or the chain loops or is too deep) the
    // path is the conversation's own workspace and settled is false: the
    // parent's row may still turn up, so the caller can ask again.
    [[nodiscard]] virtual Project projectOf(const std::string &conversation) const = 0;
};
