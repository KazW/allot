#pragma once

#include <cstdint>
#include <string>

// What there is to tell the person, as facts: the notifier words them (and
// translates them) for wherever they will see it.
struct Notification {
    enum class Kind : std::uint8_t {
        ReserveNear,     // the plan is near the line the reserve holds back
        ReserveReached,  // the plan reached it: only reserve users may go on
        BudgetNear,      // a project is near its budget
        BudgetOver,      // a project is over its budget
    };
    Kind kind = Kind::BudgetNear;
    std::string window;      // the window's name, as the provider declares it
    std::string project;     // the project's display name; empty for the reserve
    bool byDefault = false;  // the budget is the plan-wide default, not the project's own
    double percent = 0;      // of the plan used
    double limit = 0;        // the budget, or the part of the plan the reserve holds back

    // Whether it should interrupt: the line is crossed, not just near.
    [[nodiscard]] bool critical() const { return kind == Kind::ReserveReached || kind == Kind::BudgetOver; }
};

// Tells the person something, on the desktop or wherever they will see it.
class Notifier {
  public:
    Notifier() = default;
    Notifier(const Notifier &) = delete;
    Notifier &operator=(const Notifier &) = delete;
    Notifier(Notifier &&) = delete;
    Notifier &operator=(Notifier &&) = delete;
    virtual ~Notifier() = default;
    virtual void notify(const Notification &notification) = 0;
};
