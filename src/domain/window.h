#pragma once

#include <cstdint>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

// One limit window a plan has: how long it is, how it resets, and what to call
// it. A provider declares its windows; nothing else knows which exist.
//
// The id is the key everywhere a window is stored or printed: the budgets,
// readings, the report's JSON. Ids are shared by every provider, so a provider
// that isn't the first prefixes them with its own id ("codex.weekly") to keep
// the budgets of two providers apart.
struct WindowSpec {
    // How a window starts over.
    enum class Reset : std::uint8_t {
        Scheduled,  // on a fixed schedule: the next window begins the moment the last one ends
        OnUse       // with the next response: after it ends there is no window until something is sent
    };
    // When a window is worth showing.
    enum class Show : std::uint8_t {
        Always,
        WhenRead,  // once a reading of it exists
        WhenUsed   // once a reading of it is above 0%
    };

    std::string id;           // "weekly"
    std::string label;        // how lists and sentences name it: "weekly"
    std::string shortLabel;   // for narrow places, such as a status line: "wk"
    std::string title;        // how a sentence names it when the label would read wrong ("Codex"); empty: the label
    std::string limitName;    // "weekly" in "40% of the plan's weekly limit used"
    std::string budgetName;   // what a budget field is for: "Weekly limit"
    std::string hint;         // one sentence of guidance for an agent reading the status
    std::int64_t length = 0;  // ms
    Reset reset = Reset::Scheduled;
    Show show = Show::Always;
    // Only responses of a model family starting with this count towards the
    // window (a provider's per-model allowance); empty: every response.
    std::string modelFilter;
    // The provider's main window: it names the account a reset belongs to,
    // orders the projects, and is the one the by-model breakdown is of.
    bool primary = false;

    // The first reset strictly after now, or zero without a known schedule.
    [[nodiscard]] std::int64_t nextReset(std::int64_t resetsAt, std::int64_t now) const {
        if (resetsAt > now)
            return resetsAt;
        if (resetsAt <= 0 || reset == Reset::OnUse || length <= 0)
            return 0;
        return now + (length - ((now - resetsAt) % length));
    }

    [[nodiscard]] std::string name() const { return title.empty() ? label : title; }
    [[nodiscard]] bool counts(const std::string &family) const {
        return modelFilter.empty() || family.compare(0, modelFilter.size(), modelFilter) == 0;
    }
};

// What a response of each model family costs against the others, in the
// provider's own API prices: the calibration's starting point before it has
// seen enough readings to fit its own, and how a family it hasn't seen is
// scaled from the ones it has.
struct Prices {
    std::map<std::string, double> byFamily;
    double fallback = 1;  // for a family not listed
    [[nodiscard]] double of(const std::string &family) const {
        const auto found = byFamily.find(family);
        return found != byFamily.end() ? found->second : fallback;
    }
};

// What a provider is, as far as the rest of allot needs to know.
struct ProviderInfo {
    std::string id;        // "codex": stored with every row
    std::string name;      // "Codex CLI": what to call the agent
    std::string planName;  // "Codex plan": what its limits are the limits of
    std::vector<WindowSpec> windows;
    Prices prices;

    [[nodiscard]] const WindowSpec *window(const std::string &windowId) const {
        const auto found = std::find_if(windows.cbegin(), windows.cend(),
                                        [&windowId](const WindowSpec &w) { return w.id == windowId; });
        return found != windows.cend() ? &*found : nullptr;
    }
    // The primary window (the first when none says it is).
    [[nodiscard]] const WindowSpec &primary() const {
        const auto found =
            std::find_if(windows.cbegin(), windows.cend(), [](const WindowSpec &w) { return w.primary; });
        return found != windows.cend() ? *found : windows.front();
    }
};
