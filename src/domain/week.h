#pragma once

#include <QDate>
#include <QString>
#include <QTimeZone>
#include <QtGlobal>
#include <optional>

// Which week to report on, as a person names it: a step back from this one
// (0 this week, -1 last week), or a date and the week holding it.
struct WeekRequest {
    int offset = 0;
    qint64 at = 0;  // ms since epoch; when set, the week holding this moment, and offset is ignored
    [[nodiscard]] bool current() const { return at == 0 && offset == 0; }
};

// A week of an account is one run of its primary window between two resets:
// they follow the account's own reset times, so a week is a fixed number of
// milliseconds long, whatever the clock in a time zone does.
namespace Weeks {
struct Span {
    qint64 start = 0;
    qint64 end = 0;  // the reset that closes it; the next week starts here
};

// The week holding a moment, on the schedule that has a reset at `phase` and
// one every `length` after (and before) it.
Span holding(qint64 phase, qint64 length, qint64 moment);
// The week `weeks` before (negative) or after (positive) a span.
Span shifted(const Span &span, qint64 length, int weeks);

// The moment a date stands for: its noon in the zone, so that on the day of a
// reset the week it names is the one that mostly lies on that day.
qint64 noon(const QDate &date, const QTimeZone &zone);
// "0", "-1", "-2" (steps back) or "2026-11-24" (the week holding that date,
// in the zone); empty when the text is neither. Steps forward are refused:
// there is no usage in a week that hasn't happened.
std::optional<WeekRequest> parse(const QString &text, const QTimeZone &zone);
}
