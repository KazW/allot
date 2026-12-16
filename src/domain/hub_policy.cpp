#include "domain/hub_policy.h"

#include "domain/contract.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr std::string_view GroupPrefix = "group:";

[[nodiscard]] bool known(HubAction action) {
    return action == HubAction::Push || action == HubAction::Read || action == HubAction::PushReadings;
}

[[nodiscard]] bool names(const std::string &pattern, const std::string &principal) {
    ALLOT_EXPECT(!principal.empty());
    if (pattern.empty() || pattern.back() != '*')
        return pattern == principal;
    const std::size_t length = pattern.size() - 1;
    return principal.compare(0, length, pattern, 0, length) == 0;
}
}  // namespace

bool HubPolicy::allows(const std::string &principal, HubAction action) const {
    ALLOT_EXPECT(known(action));
    // A rule only ever holds the actions there are: the policy's reader makes them from capabilities it knows.
    ALLOT_EXPECT(std::all_of(rules.begin(), rules.end(), [](const Rule &rule) {
        return std::all_of(rule.actions.begin(), rule.actions.end(), known);
    }));
    if (principal.empty())
        return false;
    const auto includes = [this, &principal](const std::string &entry) {
        if (entry.compare(0, GroupPrefix.size(), GroupPrefix) != 0)
            return names(entry, principal);
        const auto group = groups.find(entry.substr(GroupPrefix.size()));
        return group != groups.end()
               && std::any_of(group->second.begin(), group->second.end(),
                              [&principal](const std::string &member) { return names(member, principal); });
    };
    return std::any_of(rules.begin(), rules.end(), [&includes, action](const Rule &rule) {
        return std::find(rule.actions.begin(), rule.actions.end(), action) != rule.actions.end()
               && std::any_of(rule.principals.begin(), rule.principals.end(), includes);
    });
}
