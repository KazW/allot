#include "domain/budgets.h"

#include "domain/contract.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
template <typename T> [[nodiscard]] bool contains(const std::vector<T> &list, const T &value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

template <typename T> void removeAll(std::vector<T> &list, const T &value) {
    list.erase(std::remove(list.begin(), list.end(), value), list.end());
}

// The position in the list, -1 when it isn't there.
int indexOf(const std::vector<std::string> &list, const std::string &value) {
    const auto found = std::find(list.begin(), list.end(), value);
    return found == list.end() ? -1 : static_cast<int>(found - list.begin());
}

// ASCII blanks only: names from a file are trimmed with Unicode rules at the edge
// (infra/config/budgetjson), before they get here.
std::string trimmed(const std::string &text) {
    const auto blank = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
    const auto first = std::find_if_not(text.begin(), text.end(), blank);
    const auto last = std::find_if_not(text.rbegin(), std::string::const_reverse_iterator(first), blank).base();
    return {first, last};
}

// The shares of `from` that `valid` accepts.
Budget validShares(const Budget &from, bool (*valid)(double)) {
    Budget budget;
    for (const auto &[window, percent] : from.shares)
        if (valid(percent))
            budget.setShare(window, percent);
    return budget;
}

// What a project is called once keyed: its key, or itself when it has none.
std::string keyOf(const std::map<std::string, std::string> &keys, const std::string &project) {
    const auto found = keys.find(project);
    return found != keys.end() ? found->second : project;
}

// A per-project map under the keys: an entry already under its key first,
// then the others in their (alphabetical) order, the first one to land winning.
template <typename T>
std::map<std::string, T> rekeyedMap(const std::map<std::string, T> &entries,
                                    const std::map<std::string, std::string> &keys) {
    std::map<std::string, T> moved;
    for (const auto &[project, value] : entries)
        if (keyOf(keys, project) == project)
            moved.insert_or_assign(project, value);
    for (const auto &[project, value] : entries)
        moved.insert({keyOf(keys, project), value});  // keeps what landed first
    return moved;
}

std::vector<std::string> rekeyedList(const std::vector<std::string> &projects,
                                     const std::map<std::string, std::string> &keys) {
    std::vector<std::string> moved;
    for (const std::string &project : projects)
        if (!contains(moved, keyOf(keys, project)))
            moved.push_back(keyOf(keys, project));
    return moved;
}
}  // namespace

void Budgets::rekey(const std::map<std::string, std::string> &keys) {
    BudgetsData moved = data();
    moved.projects = rekeyedMap(moved.projects, keys);
    moved.names = rekeyedMap(moved.names, keys);
    moved.reserveUsers = rekeyedList(moved.reserveUsers, keys);
    // Merges as the maps go: one already from its key first, then the others
    // in the order they were made, the first to land winning.
    moved.merges.clear();
    std::vector<std::string> order;
    std::copy_if(m_order.begin(), m_order.end(), std::back_inserter(order),
                 [&keys](const std::string &from) { return keyOf(keys, from) == from; });
    std::copy_if(m_order.begin(), m_order.end(), std::back_inserter(order),
                 [&keys](const std::string &from) { return keyOf(keys, from) != from; });
    std::set<std::string> kept;
    for (const std::string &from : order) {
        const std::string into = keyOf(keys, m_merges.at(from));
        if (keyOf(keys, from) != into && moved.merges.insert({keyOf(keys, from), into}).second)
            kept.insert(from);  // the first to land is the one kept
    }
    // Which merge came first still counts: a kept merge keeps its own place,
    // not that of one it won over.
    std::vector<std::string> keptOrder;
    std::copy_if(m_order.begin(), m_order.end(), std::back_inserter(keptOrder),
                 [&kept](const std::string &from) { return kept.count(from) > 0; });
    moved.mergeOrder = rekeyedList(keptOrder, keys);
    ALLOT_EXPECT(moved.mergeOrder.size() == moved.merges.size());
    // load() drops what no longer holds: a merge that would now loop, and
    // the order of merges that are gone.
    load(moved);
    // No project is left under a name that has moved to another key.
    ALLOT_EXPECT(std::none_of(m_budgets.begin(), m_budgets.end(),
                              [&](const auto &entry) { return keyOf(keys, entry.first) != entry.first; }));
}

std::vector<std::string> Budgets::mentioned() const {
    std::vector<std::string> named(m_reserveUsers);
    const auto key = [](const auto &entry) { return entry.first; };
    std::transform(m_budgets.begin(), m_budgets.end(), std::back_inserter(named), key);
    std::transform(m_names.begin(), m_names.end(), std::back_inserter(named), key);
    std::transform(m_merges.begin(), m_merges.end(), std::back_inserter(named), key);
    std::transform(m_merges.begin(), m_merges.end(), std::back_inserter(named),
                   [](const auto &entry) { return entry.second; });
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    // Each project once, in order.
    ALLOT_EXPECT(std::adjacent_find(named.begin(), named.end(), std::greater_equal<>()) == named.end());
    return named;
}

void Budgets::load(const BudgetsData &loaded) {
    m_budgets.clear();
    m_names.clear();
    m_merges.clear();
    m_order.clear();
    m_reserveUsers.clear();
    m_default = validShares(loaded.defaultBudget, Budget::validShare);
    m_reserve = validShares(loaded.reserve, Budget::validReserve);
    std::copy_if(loaded.reserveUsers.begin(), loaded.reserveUsers.end(), std::back_inserter(m_reserveUsers),
                 [&](const std::string &user) { return !user.empty() && !contains(m_reserveUsers, user); });
    // A set, not a sequence: the file's order must not decide equality.
    std::sort(m_reserveUsers.begin(), m_reserveUsers.end());
    for (const auto &[project, label] : loaded.names)
        if (!trimmed(label).empty())
            m_names.insert_or_assign(project, trimmed(label));
    // A hand-edited file could hold a loop; drop the link that closes it so
    // resolve() always ends.
    for (const auto &[from, into] : loaded.merges)
        if (!into.empty() && from != into && resolve(into) != from)
            m_merges.insert_or_assign(from, into);
    // Files from before the order was kept list merges alphabetically.
    std::copy_if(loaded.mergeOrder.begin(), loaded.mergeOrder.end(), std::back_inserter(m_order),
                 [&](const std::string &from) { return m_merges.count(from) > 0 && !contains(m_order, from); });
    for (const auto &entry : m_merges)  // the map is ordered: alphabetical
        if (!contains(m_order, entry.first))
            m_order.push_back(entry.first);
    for (const auto &[project, budget] : loaded.projects) {
        const Budget kept = validShares(budget, [](double v) { return v >= 0; });
        if (kept.isSet())
            m_budgets.insert_or_assign(project, kept);
    }
    // What was kept holds together, whatever the file said: no merge into
    // itself or round a loop (resolve() ends), one place in the order for
    // each merge and none for anything else, a sorted list of reserve users
    // without repeats, and no entry for a project with no share.
    ALLOT_EXPECT(std::all_of(m_merges.begin(), m_merges.end(), [this](const auto &link) {
        return link.first != link.second && resolve(link.second) != link.first;
    }));
    ALLOT_EXPECT(m_order.size() == m_merges.size()
                 && std::all_of(m_order.begin(), m_order.end(),
                                [this](const std::string &from) { return m_merges.count(from) > 0; }));
    ALLOT_EXPECT(std::is_sorted(m_reserveUsers.begin(), m_reserveUsers.end())
                 && std::adjacent_find(m_reserveUsers.begin(), m_reserveUsers.end()) == m_reserveUsers.end());
    ALLOT_EXPECT(
        std::all_of(m_budgets.begin(), m_budgets.end(), [](const auto &entry) { return entry.second.isSet(); }));
}

BudgetsData Budgets::data() const {
    BudgetsData data{m_budgets, m_default, m_reserve, m_reserveUsers, m_names, m_merges, m_order};
    std::sort(data.reserveUsers.begin(), data.reserveUsers.end());
    return data;
}

bool Budgets::operator==(const Budgets &other) const {
    return m_budgets == other.m_budgets && m_default == other.m_default && m_reserve == other.m_reserve
           && m_reserveUsers == other.m_reserveUsers && m_names == other.m_names && m_merges == other.m_merges
           && m_order == other.m_order;
}

Budget Budgets::get(const std::string &project) const {
    const auto found = m_budgets.find(project);
    return found != m_budgets.end() ? found->second : Budget{};
}

void Budgets::set(const std::string &project, const Budget &budget) {
    if (budget.isSet())
        m_budgets.insert_or_assign(project, budget);
    else
        m_budgets.erase(project);
}

void Budgets::clear(const std::string &project) { m_budgets.erase(project); }

std::string Budgets::name(const std::string &project) const {
    const auto found = m_names.find(project);
    return found != m_names.end() ? found->second : std::string();
}

void Budgets::setName(const std::string &project, const std::string &display) {
    if (trimmed(display).empty())
        m_names.erase(project);
    else
        m_names.insert_or_assign(project, trimmed(display));
}

void Budgets::unmerge(const std::string &from) {
    m_merges.erase(from);
    removeAll(m_order, from);
}

std::string Budgets::resolve(const std::string &project) const {
    std::string at = project;
    // Bounded by the number of links, as a guard against a loop slipping in.
    for (std::size_t i = 0; i <= m_merges.size(); ++i) {
        const auto next = m_merges.find(at);
        if (next == m_merges.end())
            break;
        at = next->second;
    }
    // The chain ended (no loop slipped in), and a merged project moved on.
    ALLOT_EXPECT(m_merges.find(at) == m_merges.end());
    ALLOT_EXPECT(at != project || m_merges.find(project) == m_merges.end());
    return at;
}

std::vector<std::string> Budgets::mergedInto(const std::string &target) const {
    // The ranking below reads a place in the order for every merge.
    ALLOT_EXPECT(m_order.size() == m_merges.size());
    std::vector<std::string> found;
    std::vector<std::string> level{target};
    // loop bound: each level holds only projects not yet in `found`, so there are at most one more level than merge
    // entries (the first level is the target alone).
    while (!level.empty()) {
        std::vector<std::string> next;
        for (const std::string &parent : level)
            for (const auto &[from, into] : m_merges)
                if (into == parent && !contains(found, from) && !contains(next, from))
                    next.push_back(from);
        found.insert(found.end(), next.begin(), next.end());
        level = next;
    }
    // A project joined the target when the last link of its chain was made.
    std::map<std::string, std::pair<int, int>> rank;
    for (const std::string &member : found) {
        int joined = -1;
        for (std::string at = member; at != target; at = m_merges.at(at))
            joined = std::max(joined, indexOf(m_order, at));
        rank.insert_or_assign(member, std::pair{joined, indexOf(m_order, member)});
    }
    std::sort(found.begin(), found.end(),
              [&](const std::string &x, const std::string &y) { return rank.at(x) < rank.at(y); });
    // Each merged project once, and never the target itself.
    ALLOT_EXPECT(found.size() <= m_merges.size());
    ALLOT_EXPECT(std::find(found.begin(), found.end(), target) == found.end());
    return found;
}

std::string Budgets::governing(const std::string &project) const {
    std::string root = resolve(project);
    // A project only has another root when it is merged.
    ALLOT_EXPECT(root == project || m_merges.count(project) > 0);
    if (get(root).isSet())
        return root;
    const std::vector<std::string> members = mergedInto(root);
    const auto held =
        std::find_if(members.begin(), members.end(), [&](const std::string &m) { return get(m).isSet(); });
    std::string result = held != members.end() ? *held : std::string();
    // Only a project merged into the root can lend it a budget.
    ALLOT_EXPECT(result.empty() || resolve(result) == root);
    return result;
}

Budget Budgets::effective(const std::string &project) const {
    const std::string from = governing(project);
    return from.empty() ? Budget{} : get(from);
}

std::optional<MergeRefusal> Budgets::merge(const std::string &from, const std::string &into) {
    ALLOT_EXPECT(m_order.size() == m_merges.size());
    if (from == into)
        return MergeRefusal::Itself;
    // Walk INTO's chain: reaching FROM anywhere along it would close a loop.
    bool loops = false;
    for (auto at = m_merges.find(into); at != m_merges.end() && !loops; at = m_merges.find(at->second))
        loops = at->second == from;
    if (loops)
        return MergeRefusal::Loop;
    m_merges.insert_or_assign(from, into);
    removeAll(m_order, from);
    m_order.push_back(from);
    // The link was made without closing a loop, and kept its place in the order.
    ALLOT_EXPECT(resolve(from) != from);
    ALLOT_EXPECT(m_order.size() == m_merges.size() && m_order.back() == from);
    return std::nullopt;
}

Budgets::Applied Budgets::applied(const std::string &project) const {
    const Budget own = effective(project);
    if (own.isSet())
        return {own, false};
    return {m_default, m_default.isSet()};
}

bool Budgets::isReserveUser(const std::string &project) const {
    // The list is kept sorted and without repeats.
    ALLOT_EXPECT(std::is_sorted(m_reserveUsers.begin(), m_reserveUsers.end()));
    const std::string root = resolve(project);
    ALLOT_EXPECT(m_merges.find(root) == m_merges.end());
    if (contains(m_reserveUsers, root))
        return true;
    const std::vector<std::string> members = mergedInto(root);
    return std::any_of(members.begin(), members.end(),
                       [&](const std::string &m) { return contains(m_reserveUsers, m); });
}

void Budgets::setReserveUser(const std::string &project, bool allowed) {
    if (allowed) {
        if (!contains(m_reserveUsers, project)) {
            m_reserveUsers.push_back(project);
            std::sort(m_reserveUsers.begin(), m_reserveUsers.end());
        }
        ALLOT_EXPECT(isReserveUser(project));
        ALLOT_EXPECT(std::is_sorted(m_reserveUsers.begin(), m_reserveUsers.end()));
        return;
    }
    // Not a reserve user means none of the merged group is: the marks that
    // would still make it one are dropped with it.
    const std::string root = resolve(project);
    removeAll(m_reserveUsers, root);
    for (const std::string &member : mergedInto(root))
        removeAll(m_reserveUsers, member);
    ALLOT_EXPECT(!isReserveUser(project));
    ALLOT_EXPECT(std::is_sorted(m_reserveUsers.begin(), m_reserveUsers.end()));
}
