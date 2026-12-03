#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

// Which week to report on, as a person names it: a step back from this one
// (0 this week, -1 last week), or a date and the week holding it.
struct WeekRequest {
    int offset = 0;
    std::int64_t at = 0;  // ms since epoch; when set, the week holding this moment, and offset is ignored
    [[nodiscard]] bool current() const { return at == 0 && offset == 0; }
};

// A calendar date, as a person writes it.
struct CivilDate {
    int year = 0;
    int month = 0;  // 1 to 12
    int day = 0;    // 1 to the month's length
};

// The person's time zone. The core has no calendar or zone database of its
// own (C++17), so the adapter answers from the system's.
class Zone {
  public:
    Zone() = default;
    Zone(const Zone &) = delete;
    Zone &operator=(const Zone &) = delete;
    Zone(Zone &&) = delete;
    Zone &operator=(Zone &&) = delete;
    virtual ~Zone() = default;
    // The moment a date stands for: its noon in the zone, so that on the day of
    // a reset the week it names is the one that mostly lies on that day.
    [[nodiscard]] virtual std::int64_t noon(const CivilDate &date) const = 0;
};

// A week of an account is one run of its primary window between two resets:
// they follow the account's own reset times, so a week is a fixed number of
// milliseconds long, whatever the clock in a time zone does.
namespace Weeks {
struct Span {
    std::int64_t start = 0;
    std::int64_t end = 0;  // the reset that closes it; the next week starts here
};

// The week holding a moment, on the schedule that has a reset at `phase` and
// one every `length` after (and before) it.
Span holding(std::int64_t phase, std::int64_t length, std::int64_t moment);
// The week `weeks` before (negative) or after (positive) a span.
Span shifted(Span span, std::int64_t length, int weeks);

// "0", "-1", "-2" (steps back) or "2026-11-24" (the week holding that date,
// in the zone); empty when the text is neither. Steps forward are refused:
// there is no usage in a week that hasn't happened.
[[nodiscard]] std::optional<WeekRequest> parse(std::string_view text, const Zone &zone);
}
