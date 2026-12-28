#pragma once

#include "domain/account.h"
#include "domain/fit.h"
#include "domain/window.h"
#include "domain/usage.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// One limit window right now: the plan's official percentage and how much of
// it this machine's projects account for.
struct WindowState {
    WindowSpec spec;
    bool known = false;   // a reading exists for the current window
    double current = -1;  // official percent now, extrapolated past the last reading
    double reading = -1;  // the last official reading
    std::int64_t readingAt = 0;
    std::int64_t start = 0;
    std::int64_t resetsAt = 0;
    double local = 0;      // percent the projects below account for
    double elsewhere = 0;  // percent no local transcript explains
    Fit fit;
    // Whether to show the window at all. Plans can drop a window (Anthropic
    // dropped the 5-hour one for older accounts, whose usage endpoint reports
    // none, or 0%), so a window may only show when there is use in it.
    std::int64_t lastSeenAt = 0;  // when the window's latest reading was taken, even if that window has ended
    bool inferredActive = false;  // an on-use window with no reading, running now as its responses show
    // Whether the account has the window right now: it shows from a reading,
    // or it runs on an account that read it recently. A share that only
    // follows another window's applies only where this holds.
    [[nodiscard]] bool available() const { return shown() || inferredActive; }
    // The plan-wide reserve in this window: percent held back, set or
    // followed from the primary window's; -1 none. Once the plan's usage
    // reaches 100 minus it, only reserve users may go on.
    double reserve = -1;
    std::string reserveFollows;                  // the window whose reserve this is, when none was set here; else empty
    static constexpr double ReserveWarning = 5;  // points before the line at which it is "near"
    // "none", "ok", "near" (within ReserveWarning points of the line), "reached"
    [[nodiscard]] std::string_view reserveState() const;
    [[nodiscard]] double reserveLine() const { return reserve < 0 ? -1 : 100 - reserve; }
    [[nodiscard]] bool shown() const {
        using Show = WindowSpec::Show;
        return spec.show == Show::Always ? known : known && (spec.show == Show::WhenRead || current > 0);
    }
};

struct WindowUsage {
    double percent = -1;         // estimated percent of the plan's window; -1 unknown
    double budget = -1;          // the project's budget in this window, set or followed; -1 none
    std::string budgetFollows;   // the window whose share this budget is, when none was set here; else empty
    bool budgetDefault = false;  // the budget is the plan-wide default, not the project's own
    // The plan's reserve against this project: "" when it doesn't apply (no
    // reserve, or the project is a reserve user), else the window's
    // reserveState(). Reached blocks the project.
    std::string reserve;
    double reserveRoom = -1;  // points of the plan left before the reserve line; -1 when it doesn't apply
    Tokens tokens;
    // "none", "ok", "near" (80% of budget, or near the reserve), "over" (over
    // budget, or blocked by the reserve)
    [[nodiscard]] std::string_view state() const;
    // The same by the budget alone: "none", "ok", "near", "over".
    [[nodiscard]] std::string_view budgetState() const;
};

struct ProjectUsage {
    std::string path;
    bool reserveUser = false;         // may use the plan's reserve
    std::string name;                 // the display name: set by the user, else the folder's
    bool renamed = false;             // name was set with `allot project rename`
    std::vector<std::string> merged;  // projects whose usage counts here, nearest first
    std::int64_t lastActive = 0;
    Tokens total;
    std::map<std::string, WindowUsage> windows;    // by window id
    std::map<std::string, Tokens> primaryByModel;  // the primary window's tokens, by model
    [[nodiscard]] std::string_view state() const;  // the worst of the windows
    // How much of its tightest budget the project has left, in percent of
    // the plan; -1 when no window has both a budget and an estimate.
    [[nodiscard]] double remaining() const;
    // The usage in a window; one the project has none in is empty.
    [[nodiscard]] WindowUsage usage(const std::string &window) const {
        const auto found = windows.find(window);
        return found != windows.end() ? found->second : WindowUsage{};
    }
    // Whether the project's row lists the window: always for the primary one,
    // and for the others when there's a budget in it, or use in it (or, for
    // a window of every model, the window showing at all).
    [[nodiscard]] bool lists(const WindowState &window) const;
    // The same for a line with room for little (a status line): a window
    // that only counts some models stays out unless it has a budget.
    [[nodiscard]] bool listsCompactly(const WindowState &window) const;
};

// The folders a directory is in, and itself, as Report::find looks for them:
// a project covers a directory when its path is one of these.
[[nodiscard]] std::set<std::string> pathsAbove(const std::string &directory);

struct Report {
    std::int64_t now = 0;
    std::string provider;              // the id of the provider the report is about
    Account account;                   // whose plan this is
    std::vector<WindowState> windows;  // as the provider declares them
    std::vector<ProjectUsage> projects;
    std::map<std::string, std::string> merges;  // merged project -> the project it ends up in

    [[nodiscard]] const WindowState *window(const std::string &id) const;
    [[nodiscard]] const WindowState &primary() const;
    // The windows worth showing: the primary one, and the others once shown().
    [[nodiscard]] std::vector<const WindowState *> shownWindows() const;

    // Whether a project is worth listing: it used the primary window, or has a
    // budget in some window.
    [[nodiscard]] bool active(const ProjectUsage &p) const;

    // The project a directory belongs to: the longest project path that is
    // the directory or one of its parents. A merged project's paths resolve
    // to the project it was merged into.
    [[nodiscard]] const ProjectUsage *find(const std::string &directory) const;
};
