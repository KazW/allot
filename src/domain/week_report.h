#pragma once

#include "domain/account.h"
#include "domain/usage.h"
#include "domain/window.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// What one project used in a week gone by.
struct WeekProject {
    std::string path;
    std::string name;
    std::vector<std::string> merged;
    Tokens tokens;
    std::map<std::string, Tokens> byModel;
    double percent = -1;    // estimated share of the plan's window; -1 when the week has no readings
    double tokenShare = 0;  // percent of the week's tokens, always known
};

// One past week of one account's primary window: usage only. Budgets have no
// history, so it says nothing of whether a project was over one.
struct WeekReport {
    std::string error;     // why there is no week to show; everything else is empty then
    std::string provider;  // the id of the provider the week is about
    Account account;
    WindowSpec window;
    int offset = 0;                     // weeks back from the current one
    std::int64_t start = 0;             // ms since epoch
    std::int64_t end = 0;               // the reset that closed it
    bool hasEarlier = false;            // some usage was recorded before this week
    bool known = false;                 // the plan's own readings of this week exist
    bool calibrated = false;            // the estimate was fitted to them, rather than split by price ratios
    double percent = -1;                // the plan's reading at the end of the week; -1 unknown
    double local = 0;                   // percent the projects below account for
    double elsewhere = 0;               // percent no local transcript explains
    Tokens tokens;                      // everything the week's projects used
    std::vector<WeekProject> projects;  // by share, largest first

    [[nodiscard]] bool ok() const { return error.empty(); }
};
