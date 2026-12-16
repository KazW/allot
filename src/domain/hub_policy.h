#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// What a caller may ask of the hub.
enum class HubAction : std::uint8_t {
    Push,          // send a machine's usage
    Read,          // ask for pools and reports
    PushReadings,  // send the plan's readings with it, which set every pool's headroom
};

// Who may do what on the hub. Whoever no rule names may do nothing.
struct HubPolicy {
    struct Rule {
        // "*" for everyone, "group:NAME", a name, or the start of one ("worker-*").
        std::vector<std::string> principals;
        std::vector<HubAction> actions;
    };
    // A group's members are names, or starts of names.
    std::map<std::string, std::vector<std::string>> groups;
    std::vector<Rule> rules;

    [[nodiscard]] bool allows(const std::string &principal, HubAction action) const;
};
