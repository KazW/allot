#include "domain/hub_policy.h"

#include "domain/contract.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr std::string_view GroupPrefix = "group:";

[[nodiscard]] bool names(const std::string &pattern, const std::string &principal) {
    ALLOT_EXPECT(!principal.empty());
    if (pattern.empty() || pattern.back() != '*')
        return pattern == principal;
    const std::size_t length = pattern.size() - 1;
    ALLOT_EXPECT(length < pattern.size());
    return principal.compare(0, length, pattern, 0, length) == 0;
}
}  // namespace

bool HubPolicy::allows(const std::string &principal, HubAction action) const {
    ALLOT_EXPECT(action == HubAction::Push || action == HubAction::Read);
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
    const bool allowed = std::any_of(rules.begin(), rules.end(), [&includes, action](const Rule &rule) {
        return std::find(rule.actions.begin(), rule.actions.end(), action) != rule.actions.end()
               && std::any_of(rule.principals.begin(), rule.principals.end(), includes);
    });
    ALLOT_EXPECT(!allowed || !rules.empty());
    return allowed;
}
