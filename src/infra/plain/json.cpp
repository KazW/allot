#include "infra/plain/json.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace Plain {
namespace {
// As deep as QJsonDocument goes.
constexpr std::size_t MaxDepth = 1024;
constexpr std::uint32_t Replacement = 0xFFFD;

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool isControl(char c) { return static_cast<unsigned char>(c) < 0x20; }

// The length of the UTF-8 sequence at the start of text; 0 when it is not valid.
std::size_t sequenceLength(std::string_view text) {
    const auto byte = [&text](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte(0);
    if (lead < 0x80)
        return 1;
    const std::size_t length = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
    if (lead < 0xC2 || lead > 0xF4 || text.size() < length)
        return 0;
    for (std::size_t i = 1; i < length; ++i)
        if ((byte(i) & 0xC0U) != 0x80)
            return 0;
    // Overlong forms, surrogates, and beyond U+10FFFF.
    const bool bad = (lead == 0xE0 && byte(1) < 0xA0) || (lead == 0xED && byte(1) > 0x9F)
                     || (lead == 0xF0 && byte(1) < 0x90) || (lead == 0xF4 && byte(1) > 0x8F);
    return bad ? 0 : length;
}

void appendUtf8(std::string &out, std::uint32_t point) {
    const auto put = [&out](std::uint32_t byte) { out.push_back(static_cast<char>(byte)); };
    if (point < 0x80) {
        put(point);
    } else if (point < 0x800) {
        put(0xC0U | (point >> 6U));
        put(0x80U | (point & 0x3FU));
    } else if (point < 0x10000) {
        put(0xE0U | (point >> 12U));
        put(0x80U | ((point >> 6U) & 0x3FU));
        put(0x80U | (point & 0x3FU));
    } else {
        put(0xF0U | (point >> 18U));
        put(0x80U | ((point >> 12U) & 0x3FU));
        put(0x80U | ((point >> 6U) & 0x3FU));
        put(0x80U | (point & 0x3FU));
    }
}

// The four hex digits at `at`; false when they aren't there.
bool hexUnit(std::string_view text, std::size_t at, std::uint32_t &unit) {
    if (at > text.size() || text.size() - at < 4)
        return false;
    static constexpr std::string_view Digits = "0123456789abcdefABCDEF";
    unit = 0;
    for (const char c : text.substr(at, 4)) {
        const std::size_t digit = Digits.find(c);
        if (digit == std::string_view::npos)
            return false;
        unit = (unit << 4U) | static_cast<std::uint32_t>(digit < 16 ? digit : digit - 6);
    }
    return true;
}

// The character of a \uXXXX escape whose digits start at `at`, which moves past
// them, and past the second half of a surrogate pair.
std::uint32_t unicodeEscape(std::string_view raw, std::size_t &at) {
    std::uint32_t unit = 0;
    static_cast<void>(hexUnit(raw, at, unit));  // checked when the document was parsed
    at += 4;
    if (unit < 0xD800 || unit > 0xDFFF)
        return unit;
    std::uint32_t low = 0;
    const bool pair =
        unit < 0xDC00 && raw.substr(at, 2) == "\\u" && hexUnit(raw, at + 2, low) && low >= 0xDC00 && low <= 0xDFFF;
    if (!pair)
        return Replacement;
    at += 6;
    return 0x10000 + ((unit - 0xD800) << 10U) + (low - 0xDC00);
}

char simpleEscape(char c) {
    switch (c) {
    case 'b':
        return '\b';
    case 'f':
        return '\f';
    case 'n':
        return '\n';
    case 'r':
        return '\r';
    case 't':
        return '\t';
    default:
        return c;
    }
}

std::string unescape(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    std::size_t at = 0;
    while (at < raw.size()) {
        const char c = raw[at++];
        if (c != '\\' || at == raw.size()) {
            out.push_back(c);
            continue;
        }
        const char kind = raw[at++];
        if (kind == 'u')
            appendUtf8(out, unicodeEscape(raw, at));
        else
            out.push_back(simpleEscape(kind));
    }
    return out;
}
}

// Reads the text once, left to right, with the open arrays and objects on a
// stack of its own.
class JsonParser {
  public:
    explicit JsonParser(Json &json) : m_json(json), m_text(json.m_text) {}

    bool parse() {
        while (true) {
            skipSpace();
            if (!value())
                return false;
            if (!afterValue())
                return false;
            if (m_open.empty()) {
                skipSpace();
                return m_at == m_text.size();
            }
        }
    }

  private:
    void skipSpace() {
        while (m_at < m_text.size() && std::string_view(" \t\n\r").find(m_text[m_at]) != std::string_view::npos)
            ++m_at;
    }

    bool take(char c) {
        if (m_at >= m_text.size() || m_text[m_at] != c)
            return false;
        ++m_at;
        return true;
    }

    // A new node, linked under the innermost open container.
    Json::Node &add(Json::Type type) {
        const auto index = static_cast<std::uint32_t>(m_json.m_nodes.size());
        if (!m_open.empty()) {
            Json::Node &parent = m_json.m_nodes[m_open.back()];
            if (parent.last == 0)
                parent.first = index;
            else
                m_json.m_nodes[parent.last].next = index;
            parent.last = index;
        }
        Json::Node &node = m_json.m_nodes.emplace_back();
        node.type = type;
        node.key = m_key;
        m_key = {};
        return node;
    }

    // One value. An array or object that isn't empty is opened, and the values
    // after its bracket are read up to the first that is complete.
    bool value() {
        while (m_at < m_text.size()) {
            const char c = m_text[m_at];
            if (c != '{' && c != '[')
                return scalar();
            if (m_open.size() >= MaxDepth)
                return false;
            ++m_at;
            add(c == '{' ? Json::Type::Object : Json::Type::Array);
            skipSpace();
            if (take(c == '{' ? '}' : ']'))
                return true;
            m_open.push_back(static_cast<std::uint32_t>(m_json.m_nodes.size() - 1));
            if (c == '{' && !key())
                return false;
        }
        return false;
    }

    // What follows a complete value: closing brackets, then a comma if anything is still open.
    bool afterValue() {
        while (!m_open.empty()) {
            const bool object = m_json.m_nodes[m_open.back()].type == Json::Type::Object;
            skipSpace();
            if (take(',')) {
                skipSpace();
                return !object || key();
            }
            if (!take(object ? '}' : ']'))
                return false;
            m_open.pop_back();
        }
        return true;
    }

    bool key() {
        if (!string(m_key))
            return false;
        skipSpace();
        if (!take(':'))
            return false;
        skipSpace();
        return true;
    }

    bool scalar() {
        const char c = m_text[m_at];
        if (c == '"') {
            Json::Span span;
            if (!string(span))
                return false;
            add(Json::Type::String).literal = span;
            return true;
        }
        if (c == '-' || isDigit(c))
            return number();
        return word("null", Json::Type::Null) || word("true", Json::Type::Bool) || word("false", Json::Type::Bool);
    }

    bool word(std::string_view expected, Json::Type type) {
        if (m_text.substr(m_at, expected.size()) != expected)
            return false;
        m_at += expected.size();
        add(type).number = expected == "true" ? 1 : 0;
        return true;
    }

    bool digits() {
        const std::size_t from = m_at;
        while (m_at < m_text.size() && isDigit(m_text[m_at]))
            ++m_at;
        return m_at > from;
    }

    bool number() {
        const std::size_t from = m_at;
        take('-');
        if (!take('0') && !digits())
            return false;
        if (take('.') && !digits())
            return false;
        if (take('e') || take('E')) {
            if (!take('+'))
                take('-');
            if (!digits())
                return false;
        }
        double parsed = 0;
        const std::string written(m_text.substr(from, m_at - from));
        const char *last = std::next(written.data(), static_cast<std::ptrdiff_t>(written.size()));
        const auto [end, error] = std::from_chars(written.data(), last, parsed);
        // Out of range covers a number too small to hold as well; neither is a count or a time.
        if (end != last || (error != std::errc() && error != std::errc::result_out_of_range))
            return false;
        auto &node = add(Json::Type::Number);
        node.literal = {from, m_at - from};
        node.number = error == std::errc() ? parsed : 0;
        return true;
    }

    // A string's characters, between its quotes, checked but still escaped.
    bool string(Json::Span &span) {
        if (!take('"'))
            return false;
        const std::size_t from = m_at;
        while (m_at < m_text.size() && m_text[m_at] != '"') {
            if (m_text[m_at] == '\\') {
                if (!escape())
                    return false;
                continue;
            }
            // A control character must be escaped.
            const std::size_t length = isControl(m_text[m_at]) ? 0 : sequenceLength(m_text.substr(m_at, 4));
            if (length == 0)
                return false;
            m_at += length;
        }
        span = {from, m_at - from};
        return take('"');
    }

    bool escape() {
        ++m_at;
        std::uint32_t unit = 0;
        if (take('u')) {
            if (!hexUnit(m_text, m_at, unit))
                return false;
            m_at += 4;
            return true;
        }
        if (m_at >= m_text.size() || isControl(m_text[m_at]))
            return false;
        const std::size_t length = sequenceLength(m_text.substr(m_at, 4));
        m_at += length;
        return length > 0;
    }

    Json &m_json;
    std::string_view m_text;
    std::size_t m_at = 0;
    Json::Span m_key;
    std::vector<std::uint32_t> m_open;
};

Json::Json(std::string_view text) : m_text(text) {
    // Every value takes at least one character, so the indices fit.
    const bool fits = text.size() < std::numeric_limits<std::uint32_t>::max();
    if (!fits || !JsonParser(*this).parse())
        m_nodes.clear();
}

bool JsonValue::isString() const { return m_json != nullptr && m_json->m_nodes[m_index].type == Json::Type::String; }

bool JsonValue::isNumber() const { return m_json != nullptr && m_json->m_nodes[m_index].type == Json::Type::Number; }

bool JsonValue::isTrue() const {
    return m_json != nullptr && m_json->m_nodes[m_index].type == Json::Type::Bool
           && m_json->m_nodes[m_index].number > 0;
}

std::string JsonValue::text() const {
    return isString() ? unescape(m_json->raw(m_json->m_nodes[m_index].literal)) : std::string();
}

double JsonValue::number() const { return isNumber() ? m_json->m_nodes[m_index].number : 0; }

std::int64_t JsonValue::integer() const {
    if (!isNumber())
        return 0;
    // A double cannot distinguish adjacent token counts above 2^53.
    const std::string_view literal = m_json->raw(m_json->m_nodes[m_index].literal);
    const char *const start = literal.data();
    const char *const last = std::next(start, static_cast<std::ptrdiff_t>(literal.size()));
    std::int64_t exact = 0;
    const auto [end, error] = std::from_chars(start, last, exact);
    if (end == last)
        return error == std::errc() ? exact : 0;
    const double value = number();
    constexpr double Limit = 9.2e18;
    return std::isfinite(value) && std::abs(value) < Limit ? static_cast<std::int64_t>(value) : 0;
}

JsonValue JsonValue::operator[](std::string_view key) const {
    JsonValue found;
    if (m_json == nullptr || m_json->m_nodes[m_index].type != Json::Type::Object)
        return found;
    for (JsonValue member = first(); member.exists(); member = member.next()) {
        const std::string_view raw = m_json->raw(m_json->m_nodes[member.m_index].key);
        const bool escaped = raw.find('\\') != std::string_view::npos;
        if (escaped ? unescape(raw) == key : raw == key)
            found = member;
    }
    return found;
}

JsonValue JsonValue::first() const {
    const std::uint32_t index = m_json != nullptr ? m_json->m_nodes[m_index].first : 0;
    return index == 0 ? JsonValue() : JsonValue(m_json, index);
}

JsonValue JsonValue::next() const {
    const std::uint32_t index = m_json != nullptr ? m_json->m_nodes[m_index].next : 0;
    return index == 0 ? JsonValue() : JsonValue(m_json, index);
}

std::string jsonString(std::string_view text) {
    static constexpr std::string_view Hex = "0123456789abcdef";
    std::string out = "\"";
    std::size_t at = 0;
    while (at < text.size()) {
        const char c = text[at];
        const auto byte = static_cast<unsigned char>(c);
        // Valid UTF-8 is kept as it is; a byte that isn't becomes U+FFFD.
        const std::size_t length = byte < 0x80 ? 1 : sequenceLength(text.substr(at, 4));
        if (length == 0) {
            appendUtf8(out, Replacement);
            ++at;
            continue;
        }
        if (c == '"' || c == '\\') {
            out += {'\\', c};
        } else if (byte < 0x20) {
            out += "\\u00";
            out += {Hex[byte >> 4U], Hex[byte & 0xFU]};
        } else {
            out.append(text.substr(at, length));
        }
        at += length;
    }
    return out + '"';
}
}
