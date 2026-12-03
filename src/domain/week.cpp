#include "domain/week.h"

#include "domain/contract.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace {
[[nodiscard]] constexpr bool isDigit(char c) { return c >= '0' && c <= '9'; }

[[nodiscard]] constexpr bool isSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

// The ASCII characters Unicode counts as punctuation (not symbols such as
// '+' or '='), which may separate the parts of a date.
[[nodiscard]] constexpr bool isSeparator(char c) {
    constexpr std::string_view punctuation = "!\"#%&'()*,-./:;?@[\\]_{}";
    return punctuation.find(c) != std::string_view::npos;
}

// A whole number of at most `int` range, with an optional sign and spaces
// around it; nothing else.
[[nodiscard]] std::optional<int> parseSteps(std::string_view text) {
    // loop bound: each pass drops one character of `text`.
    while (!text.empty() && isSpace(text.front()))
        text.remove_prefix(1);
    // loop bound: each pass drops one character of `text`.
    while (!text.empty() && isSpace(text.back()))
        text.remove_suffix(1);
    const bool negative = !text.empty() && text.front() == '-';
    if (!text.empty() && (text.front() == '-' || text.front() == '+'))
        text.remove_prefix(1);
    if (text.empty())
        return std::nullopt;
    std::int64_t value = 0;
    for (const char c : text) {  // bounded by the text's length
        // The loop keeps the value within one past `int`'s range, so scaling it by ten can't overflow.
        ALLOT_EXPECT(value >= 0 && value <= std::int64_t{std::numeric_limits<int>::max()} + 1);
        if (!isDigit(c))
            return std::nullopt;
        value = (value * 10) + (c - '0');
        if (value > std::int64_t{std::numeric_limits<int>::max()} + 1)
            return std::nullopt;
    }
    // Only digits were added up, so the sign is applied to a magnitude.
    ALLOT_EXPECT(value >= 0);
    value = negative ? -value : value;
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
        return std::nullopt;
    return static_cast<int>(value);
}

// `count` digits at `from`, as a number; nothing when any is not a digit.
[[nodiscard]] std::optional<int> digits(std::string_view text, std::size_t from, std::size_t count) {
    // The caller has checked the text is long enough, and `count` digits fit an int.
    ALLOT_EXPECT(from + count <= text.size());
    ALLOT_EXPECT(count >= 1 && count <= 9);
    int value = 0;
    for (std::size_t i = from; i < from + count; ++i) {  // bounded by count
        if (!isDigit(text[i]))
            return std::nullopt;
        value = (value * 10) + (text[i] - '0');
    }
    return value;
}

[[nodiscard]] bool isLeap(int year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

int monthLength(int year, int month) {
    // Only a month of a year isValid() has looked at gets here.
    ALLOT_EXPECT(month >= 1 && month <= 12);
    ALLOT_EXPECT(year >= 1);
    switch (month) {
    case 2:
        return isLeap(year) ? 29 : 28;
    case 4:
    case 6:
    case 9:
    case 11:
        return 30;
    default:
        return 31;
    }
}

[[nodiscard]] bool isValid(CivilDate d) {
    if (d.year < 1 || d.year > 9999 || d.month < 1 || d.month > 12 || d.day < 1)
        return false;
    return d.day <= monthLength(d.year, d.month);
}

// "yyyy-MM-dd", the dashes being any punctuation, and anything after it that
// doesn't continue the day's digits ("2026-11-24T10:00" names its date).
[[nodiscard]] std::optional<CivilDate> parseDate(std::string_view text) {
    constexpr std::size_t width = 10;
    if (text.size() < width || !isSeparator(text[4]) || !isSeparator(text[7])
        || (text.size() > width && isDigit(text[width])))
        return std::nullopt;
    const std::optional<int> year = digits(text, 0, 4);
    const std::optional<int> month = digits(text, 5, 2);
    const std::optional<int> day = digits(text, 8, 2);
    if (!year || !month || !day)
        return std::nullopt;
    // Four digits and two, twice: what digits() read can't be wider.
    ALLOT_EXPECT(*year <= 9999);
    ALLOT_EXPECT(*month <= 99 && *day <= 99);
    const CivilDate date{*year, *month, *day};
    return isValid(date) ? std::optional<CivilDate>(date) : std::nullopt;
}
}

namespace Weeks {
Span holding(std::int64_t phase, std::int64_t length, std::int64_t moment) {
    // The first reset after the moment closes the week it is in.
    std::int64_t ahead = (phase - moment) % length;
    if (ahead <= 0)
        ahead += length;
    const std::int64_t end = moment + ahead;
    return {end - length, end};
}

Span shifted(Span span, std::int64_t length, int weeks) {
    const std::int64_t shift = static_cast<std::int64_t>(weeks) * length;
    return {span.start + shift, span.end + shift};
}

[[nodiscard]] std::optional<WeekRequest> parse(std::string_view text, const Zone &zone) {
    if (const std::optional<int> steps = parseSteps(text)) {
        if (*steps > 0)
            return std::nullopt;
        return WeekRequest{*steps, 0};
    }
    const std::optional<CivilDate> date = parseDate(text);
    if (!date)
        return std::nullopt;
    // The zone is asked about a real date only.
    ALLOT_EXPECT(date->year >= 1 && date->year <= 9999);
    ALLOT_EXPECT(date->month >= 1 && date->month <= 12);
    ALLOT_EXPECT(date->day >= 1 && date->day <= 31);
    return WeekRequest{0, zone.noon(*date)};
}
}
