#pragma once

#include "domain/contract.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>

// What one project had been given of a window the last time a report was
// built, and the usage that share was worked out from. A window's tokens only
// grow, so a share only grows: later reports keep it and add the cost of what
// came after. Only a reading of the plan below what is held starts them over
// (see replacesStored).
struct ProjectShare {
    double percent = 0;                     // of the plan's window
    std::map<std::string, double> counted;  // cost units counted into it, by model family
    bool operator==(const ProjectShare &other) const { return percent == other.percent && counted == other.counted; }
};

// The shares of one window of one account, for one run of that window.
struct WindowShares {
    std::int64_t start = 0;  // ms since epoch; the window these shares are of
    std::map<std::string, ProjectShare> projects;
    // Set by a store that couldn't read them; not part of the shares.
    bool failed = false;
    // The store's share generation when these were loaded, not part of the
    // shares: a repair of the usage rows bumps it, and a save made from an
    // older one is refused, so shares worked out before a repair don't come back.
    std::int64_t generation = 0;
    bool operator==(const WindowShares &other) const { return start == other.start && projects == other.projects; }
};

// The shares of every project, added up.
[[nodiscard]] inline double totalPercent(const WindowShares &shares) {
    double total = 0;
    for (const auto &[project, share] : shares.projects)
        total += share.percent;
    return total;
}

// Whether shares add up to more than the plan's reading (-1 for none, which
// nothing exceeds), beyond a rounding.
[[nodiscard]] inline bool exceedsReading(const WindowShares &shares, double reading) {
    return reading >= 0 && totalPercent(shares) > reading + 1e-9;
}

// Whether `incoming` shares replace the `stored` ones of the same window
// instead of being merged into them: the plan's reading fell below what is
// stored (the provider raised the allotment or reset the window early), and
// the incoming ones fit it. Merged, the stored ones would stay too high until
// the window ended.
[[nodiscard]] inline bool replacesStored(const WindowShares &stored, const WindowShares &incoming, double reading) {
    return exceedsReading(stored, reading) && !exceedsReading(incoming, reading);
}

// What `incoming` shares may add to the `stored` ones of the same window
// within `reading`, the plan's reading (-1 for none). Reports built from the
// same stored state can each spend the room the reading leaves on different
// projects; merging them by the larger of each share would add up to more than
// the reading. So only the growth is cut back, evenly, to the room that is
// left now. Nothing falls below its stored value. Returns the percentages to
// merge in, by project.
inline std::map<std::string, double> roomedPercents(const WindowShares &stored, const WindowShares &incoming,
                                                    double reading) {
    const auto storedPercent = [&stored](const std::string &project) {
        const auto found = stored.projects.find(project);
        return found != stored.projects.end() ? found->second.percent : 0.0;
    };
    const double held = totalPercent(stored);
    double growth = 0;
    for (const auto &[project, share] : incoming.projects)
        growth += std::max(0.0, share.percent - storedPercent(project));
    const double factor = reading < 0 || growth <= 0 ? 1.0 : std::min(1.0, std::max(0.0, reading - held) / growth);
    // Growth is only ever cut back, never turned into a cut or a bonus.
    ALLOT_EXPECT(factor >= 0 && factor <= 1);
    std::map<std::string, double> out;
    for (const auto &[project, share] : incoming.projects) {
        const double have = storedPercent(project);
        out.insert_or_assign(project, have + (std::max(0.0, share.percent - have) * factor));
        // Nothing falls below its stored value.
        ALLOT_EXPECT(out.at(project) >= have);
    }
    // One answer per incoming project.
    ALLOT_EXPECT(out.size() == incoming.projects.size());
    return out;
}
