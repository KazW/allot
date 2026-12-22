#include "infra/plain/isotime.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

namespace Plain {
namespace {
// Reads fixed-width numbers and marks off the front of a text.
class Reader {
  public:
    explicit Reader(std::string_view text) : m_text(text) {}

    [[nodiscard]] bool atEnd() const { return m_text.empty(); }

    bool take(char c) {
        if (m_text.empty() || m_text.front() != c)
            return false;
        m_text.remove_prefix(1);
        return true;
    }

    std::optional<int> number(std::size_t width) {
        if (m_text.size() < width)
            return std::nullopt;
        int value = 0;
        for (const char c : m_text.substr(0, width)) {
            if (c < '0' || c > '9')
                return std::nullopt;
            value = (value * 10) + (c - '0');
        }
        m_text.remove_prefix(width);
        return value;
    }

    // The digits after a decimal point as ms of a unit that is `unit` ms long,
    // rounded, so up to the whole unit.
    std::optional<int> fraction(int unit) {
        double value = 0;
        double scale = unit;
        std::size_t read = 0;
        for (; read < m_text.size() && m_text[read] >= '0' && m_text[read] <= '9'; ++read) {
            scale /= 10;
            value += scale * (m_text[read] - '0');
        }
        m_text.remove_prefix(read);
        if (read == 0)
            return std::nullopt;
        return static_cast<int>(std::lround(value));
    }

  private:
    std::string_view m_text;
};

// No clock is further from UTC than this, in seconds; it is also Qt's limit.
constexpr std::int64_t MostOffset = std::int64_t{16} * 3600;

struct Fields {
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    int ms = 0;
};

bool leap(int year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

bool valid(const Fields &f) {
    static constexpr std::array<int, 12> days{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (f.year < 1 || f.month < 1 || f.month > 12 || f.day < 1)
        return false;
    const int last = days.at(static_cast<std::size_t>(f.month) - 1) + (f.month == 2 && leap(f.year) ? 1 : 0);
    // 24:00 is the midnight that ends the day.
    const bool midnight = f.hour == 24 && f.minute == 0 && f.second == 0 && f.ms == 0;
    return f.day <= last && (f.hour < 24 || midnight) && f.minute < 60 && f.second < 60;
}

// Days from 1970-01-01 in the Gregorian calendar, counting years from March so
// that a leap day comes last.
std::int64_t daysSinceEpoch(const Fields &f) {
    const std::int64_t year = f.month <= 2 ? f.year - 1 : f.year;
    const std::int64_t month = (f.month + 9) % 12;
    const std::int64_t dayOfYear = (((153 * month) + 2) / 5) + f.day - 1;
    return (365 * year) + (year / 4) - (year / 100) + (year / 400) + dayOfYear - 719468;
}

bool readFields(Reader &in, Fields &f) {
    const auto part = [&in](int &field, std::size_t width) {
        const std::optional<int> value = in.number(width);
        field = value.value_or(0);
        return value.has_value();
    };
    if (!part(f.year, 4) || !in.take('-') || !part(f.month, 2) || !in.take('-') || !part(f.day, 2))
        return false;
    if ((!in.take('T') && !in.take(' ')) || !part(f.hour, 2) || !in.take(':') || !part(f.minute, 2))
        return false;
    const bool seconds = in.take(':');
    if (seconds && !part(f.second, 2))
        return false;
    if (in.take('.') || in.take(',')) {
        // Of the last field there is.
        const std::optional<int> ms = in.fraction(seconds ? 1000 : 60000);
        f.ms = ms.value_or(0);
        return ms.has_value() && valid(f);
    }
    return valid(f);
}

// Seconds since the epoch of a time on this machine's clock.
std::int64_t localSeconds(const Fields &f) {
    std::tm local{};
    local.tm_year = f.year - 1900;
    local.tm_mon = f.month - 1;
    local.tm_mday = f.day;
    local.tm_hour = f.hour;
    local.tm_min = f.minute;
    local.tm_sec = f.second;
    local.tm_isdst = -1;
    return std::mktime(&local);
}
}  // namespace

std::int64_t parseIsoTime(std::string_view text) {
    Reader in(text);
    Fields f;
    if (!readFields(in, f))
        return 0;
    if (in.atEnd())
        return (localSeconds(f) * 1000) + f.ms;
    std::int64_t offset = 0;
    if (!in.take('Z')) {
        const bool east = in.take('+');
        if (!east && !in.take('-'))
            return 0;
        const std::optional<int> hours = in.number(2);
        const bool colon = in.take(':');
        const std::optional<int> minutes = in.atEnd() && !colon ? std::optional<int>(0) : in.number(2);
        if (!hours || !minutes || *minutes > 59)
            return 0;
        const std::int64_t away = ((*hours * 60LL) + *minutes) * 60;
        if (away > MostOffset)
            return 0;
        offset = east ? away : -away;
    }
    if (!in.atEnd())
        return 0;
    const std::int64_t seconds =
        (daysSinceEpoch(f) * 86400) + (f.hour * 3600LL) + (f.minute * 60LL) + f.second - offset;
    return (seconds * 1000) + f.ms;
}

std::int64_t parseHttpDate(std::string_view text) {
    static constexpr std::string_view months = "JanFebMarAprMayJunJulAugSepOctNovDec";
    static constexpr std::string_view days = "MonTueWedThuFriSatSun";
    static constexpr std::size_t length = 29;
    if (text.size() != length || days.find(text.substr(0, 3)) % 3 != 0 || text.substr(3, 2) != ", " || text[7] != ' '
        || text[11] != ' ' || text[16] != ' ' || text.substr(25) != " GMT")
        return 0;
    const std::size_t month = months.find(text.substr(8, 3));
    if (month == std::string_view::npos || month % 3 != 0)
        return 0;
    const std::size_t number = (month / 3) + 1;
    std::string iso(text.substr(12, 4));
    iso += number < 10 ? "-0" : "-";
    iso += std::to_string(number);
    iso += '-';
    iso += text.substr(5, 2);
    iso += 'T';
    iso += text.substr(17, 8);
    iso += 'Z';
    return parseIsoTime(iso);
}
}
