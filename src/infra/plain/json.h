#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A read-only JSON parser on the standard library alone, for the adapters that
// must build without Qt. It accepts what QJsonDocument accepts in a transcript
// and answers like QJsonValue: a member that is missing, or of another type,
// reads as empty text, 0 or no children.
namespace Plain {
class Json;

// A value inside a Json, which must outlive it.
class JsonValue {
  public:
    JsonValue() = default;

    [[nodiscard]] bool exists() const { return m_json != nullptr; }
    [[nodiscard]] bool isString() const;
    [[nodiscard]] bool isNumber() const;
    [[nodiscard]] bool isTrue() const;
    [[nodiscard]] std::string text() const;
    [[nodiscard]] double number() const;
    // The number cut to a whole one; 0 when it doesn't fit.
    [[nodiscard]] std::int64_t integer() const;
    // An object's member. Of several with one name the last counts.
    [[nodiscard]] JsonValue operator[](std::string_view key) const;
    // An array's items (or an object's members) in order:
    // for (JsonValue v = array.first(); v.exists(); v = v.next()).
    [[nodiscard]] JsonValue first() const;
    [[nodiscard]] JsonValue next() const;

  private:
    friend class Json;
    JsonValue(const Json *json, std::uint32_t index) : m_json(json), m_index(index) {}

    const Json *m_json = nullptr;
    std::uint32_t m_index = 0;
};

class Json {
  public:
    // Text that is not JSON gives a document whose root doesn't exist.
    explicit Json(std::string_view text);

    [[nodiscard]] JsonValue root() const { return m_nodes.empty() ? JsonValue() : JsonValue(this, 0); }

  private:
    friend class JsonValue;
    friend class JsonParser;

    enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };
    struct Span {
        std::size_t from = 0;
        std::size_t length = 0;
    };
    // The values in the order they were read, linked to their siblings; index 0
    // is the root, which is nobody's child, so 0 also means "none".
    struct Node {
        Type type = Type::Null;
        Span key;
        Span literal;  // A still-escaped string or the original number.
        double number = 0;
        std::uint32_t first = 0;
        std::uint32_t last = 0;
        std::uint32_t next = 0;
    };

    [[nodiscard]] std::string_view raw(Span span) const {
        return std::string_view(m_text).substr(span.from, span.length);
    }

    std::string m_text;
    std::vector<Node> m_nodes;
};

// Text as a JSON string, quotes included; a byte that isn't valid UTF-8
// becomes U+FFFD, so what comes out is always valid JSON.
std::string jsonString(std::string_view text);
}
