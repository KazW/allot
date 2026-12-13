#pragma once

#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// A project's share of the plan, in percent of each limit window, by window
// id (see WindowSpec): the shares set explicitly, which are all the stored
// budgets hold. A window with no entry follows the provider's primary window's
// share (effective, follows), and has no budget when that has none either.
struct Budget {
    std::map<std::string, double> shares;
    static Budget of(std::initializer_list<std::pair<const std::string, double>> shares) {
        return {std::map<std::string, double>(shares)};
    }
    // Whether a number is a share of the plan one can budget: above 0, at most 100.
    [[nodiscard]] static bool validShare(double percent) { return percent > 0 && percent <= 100; }
    // Whether a number is a reserve one can hold back: above 0, below 100.
    [[nodiscard]] static bool validReserve(double percent) { return percent > 0 && percent < 100; }
    // The share for a window, or a negative number when it has none.
    [[nodiscard]] double share(const std::string &window) const {
        const auto found = shares.find(window);
        return found != shares.end() ? found->second : -1;
    }
    // The share that applies in a window: its own when set, else the primary
    // window's (an unset window follows it); negative when neither is set.
    [[nodiscard]] double effective(const std::string &window, const std::string &primary) const {
        const double own = share(window);
        return own >= 0 ? own : share(primary);
    }
    // Whether the window has no share of its own and so follows the primary's.
    [[nodiscard]] bool follows(const std::string &window, const std::string &primary) const {
        return window != primary && share(window) < 0 && share(primary) >= 0;
    }
    // A negative percent removes the window's share.
    void setShare(const std::string &window, double percent) {
        if (percent < 0)
            shares.erase(window);
        else
            shares.insert_or_assign(window, percent);
    }
    [[nodiscard]] bool isSet() const { return !shares.empty(); }
    bool operator==(const Budget &o) const { return shares == o.shares; }
};

// Everything a Budgets holds, as plain values, for the adapter that reads and
// writes the budgets file. load() cleans what it is given; data() is what to write.
struct BudgetsData {
    std::map<std::string, Budget> projects;
    Budget defaultBudget, reserve;
    std::vector<std::string> reserveUsers;
    std::map<std::string, std::string> names, merges;
    std::vector<std::string> mergeOrder;  // merged projects, oldest merge first
};

// Why a merge was refused.
enum class MergeRefusal : std::uint8_t { Itself, Loop };

// The budgets, names and merges, keyed by project path, as the budgets file
// (budgets.json, now the document kept in the database's settings) holds them:
// {"projects": {"/home/me/Work/app": {"weekly": 25, "session": 40}},
//  (each project maps window ids to percents; the keys are the ids the
//  providers declare, which for the first provider are the names this file
//  has always used, so a file from before windows were declared reads as it is)
//  "default":  {"weekly": 5},   // the budget of every project without its own
//  "reserve":  {"weekly": 10},  // percent of each window held back for the reserve users
//  "reserveUsers": ["/home/me/Work/infra"],  // projects that may use the reserve
//  (all three are left out while unset, so files from before them read as they are)
//  "names":    {"/home/me/Work/app": "storefront"},
//  "merges":   {"/home/me/Work/old-app": "/home/me/Work/app"},
//  "mergeOrder": ["/home/me/Work/old-app"]}  // oldest merge first
// Display names and merges live in the same file because they are the same
// kind of per-project setting, and so the window's undo history (which
// snapshots toJson) covers all three. A merge is only a mapping: nothing is
// removed from "projects", so unmerging restores the earlier split exactly.
class Budgets {
  public:
    [[nodiscard]] const std::map<std::string, Budget> &all() const { return m_budgets; }
    [[nodiscard]] Budget get(const std::string &project) const;
    void set(const std::string &project, const Budget &budget);
    void clear(const std::string &project);

    // The budget that governs a project, as the shares set explicitly (a
    // window that follows the primary one is resolved with Budget::effective):
    // its own, or when it has none, that
    // of the project that joined it first and has one (see mergedInto), so a
    // later merge never changes which budget governs. A merged project's own
    // entry is kept but ignored while the merge lasts.
    [[nodiscard]] Budget effective(const std::string &project) const;
    // The project whose budget entry effective() uses; empty when none has one.
    [[nodiscard]] std::string governing(const std::string &project) const;

    // What holds a project: its own budget (see effective), else the default
    // budget when one is set, else nothing.
    struct Applied {
        Budget budget;
        bool byDefault = false;  // the budget is the default one, not the project's own
    };
    [[nodiscard]] Applied applied(const std::string &project) const;

    // The budget of every project that has none of its own; unset: they are not capped.
    [[nodiscard]] const Budget &defaultBudget() const { return m_default; }
    void setDefaultBudget(const Budget &budget) { m_default = budget; }

    // The plan-wide reserve: the percent of each window held back, as a map
    // of window ids that follows the primary window like a budget does. Once
    // a window's usage reaches 100 minus it, only reserve users may go on.
    [[nodiscard]] const Budget &reserve() const { return m_reserve; }
    void setReserve(const Budget &held) { m_reserve = held; }
    // The projects marked as reserve users, as set (merges aside).
    [[nodiscard]] const std::vector<std::string> &reserveUsers() const { return m_reserveUsers; }
    // A merged project is one when it, the project it ended up in, or any
    // project merged into that one is marked: the budget's rule, which also
    // lets a merged project's mark return when it is split out.
    [[nodiscard]] bool isReserveUser(const std::string &project) const;
    void setReserveUser(const std::string &project, bool allowed);

    // The display name set for a project, or empty for its folder name.
    [[nodiscard]] std::string name(const std::string &project) const;
    void setName(const std::string &project, const std::string &display);
    [[nodiscard]] const std::map<std::string, std::string> &names() const { return m_names; }

    // Merges: FROM's usage, history and budget count under INTO.
    [[nodiscard]] const std::map<std::string, std::string> &merges() const { return m_merges; }
    // The project a path ends up in after following every merge.
    [[nodiscard]] std::string resolve(const std::string &project) const;
    // Every project merged into target, directly or through a chain, in the
    // order they joined it (a chain joins when its last link was made).
    [[nodiscard]] std::vector<std::string> mergedInto(const std::string &target) const;
    // Refuses merging a project into itself and merges that would loop,
    // returning why; nothing on success. A refusal leaves everything unchanged.
    [[nodiscard]] std::optional<MergeRefusal> merge(const std::string &from, const std::string &into);
    void unmerge(const std::string &from);

    // Moves every project path that has a key (path -> key) to its key: its
    // budget, name, reserve mark and merges. Where two paths share a key, or
    // the key has an entry already, the key's own entry wins, then the
    // alphabetically first path's. A merge whose two ends share a key is gone:
    // they are one project now. Names that aren't in `keys` stay as they are.
    void rekey(const std::map<std::string, std::string> &keys);
    // Every project named anywhere: with a budget, a name, the reserve mark,
    // or either end of a merge; each once, in order.
    [[nodiscard]] std::vector<std::string> mentioned() const;

    // Replaces everything with `loaded`, dropping what can't hold: shares out of
    // range, a merge that would close a loop, an empty or blank name.
    void load(const BudgetsData &loaded);
    [[nodiscard]] BudgetsData data() const;
    bool operator==(const Budgets &other) const;

  private:
    std::map<std::string, Budget> m_budgets;
    Budget m_default, m_reserve;
    std::vector<std::string> m_reserveUsers;
    std::map<std::string, std::string> m_names, m_merges;
    std::vector<std::string> m_order;  // merged projects, oldest merge first
};
