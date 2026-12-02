#pragma once

#include <algorithm>

#include <QHash>
#include <QString>
#include <cstdint>
#include <numeric>

// What one project had been given of a window the last time a report was
// built, and the usage that share was worked out from. A window's tokens only
// grow, so a share only grows: later reports keep it and add the cost of what
// came after.
struct ProjectShare {
    double percent = 0;              // of the plan's window
    QHash<QString, double> counted;  // cost units counted into it, by model family
    bool operator==(const ProjectShare &other) const { return percent == other.percent && counted == other.counted; }
};

// The shares of one window of one account, for one run of that window.
struct WindowShares {
    std::int64_t start = 0;  // ms since epoch; the window these shares are of
    QHash<QString, ProjectShare> projects;
    // Set by a store that couldn't read them; not part of the shares.
    bool failed = false;
    bool operator==(const WindowShares &other) const { return start == other.start && projects == other.projects; }
};

// What `incoming` shares may add to the `stored` ones of the same window
// within `reading`, the plan's reading (-1 for none). Reports built from the
// same stored state can each spend the room the reading leaves on different
// projects; merging them by the larger of each share would add up to more than
// the reading. So only the growth is cut back, evenly, to the room that is
// left now. Nothing falls below its stored value. Returns the percentages to
// merge in, by project.
inline QHash<QString, double> roomedPercents(const WindowShares &stored, const WindowShares &incoming, double reading) {
    const double held = std::accumulate(stored.projects.cbegin(), stored.projects.cend(), 0.0,
                                        [](double sum, const ProjectShare &p) { return sum + p.percent; });
    double growth = 0;
    for (auto it = incoming.projects.begin(); it != incoming.projects.end(); ++it)
        growth += std::max(0.0, it->percent - stored.projects.value(it.key()).percent);
    const double factor = reading < 0 || growth <= 0 ? 1.0 : std::min(1.0, std::max(0.0, reading - held) / growth);
    QHash<QString, double> out;
    for (auto it = incoming.projects.begin(); it != incoming.projects.end(); ++it) {
        const double have = stored.projects.value(it.key()).percent;
        out.insert(it.key(), have + (std::max(0.0, it->percent - have) * factor));
    }
    return out;
}
