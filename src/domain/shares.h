#pragma once

#include <QHash>
#include <QString>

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
    qint64 start = 0;  // ms since epoch; the window these shares are of
    QHash<QString, ProjectShare> projects;
    // Set by a store that couldn't read them; not part of the shares.
    bool failed = false;
    bool operator==(const WindowShares &other) const { return start == other.start && projects == other.projects; }
};
