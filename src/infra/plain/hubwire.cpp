#include "infra/plain/hubwire.h"

#include "infra/plain/json.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Plain {
namespace {
// Writes one object, member by member.
class ObjectText {
  public:
    ObjectText &put(std::string_view key, std::string_view value) { return raw(key, jsonString(value)); }
    ObjectText &put(std::string_view key, std::int64_t value) { return raw(key, std::to_string(value)); }
    ObjectText &put(std::string_view key, double value) {
        std::array<char, 32> digits{};
        // The longest double is 24 characters, so a zero always ends it.
        std::to_chars(digits.data(), std::next(digits.data(), std::ptrdiff_t{digits.size() - 1}), value);
        return raw(key, std::isfinite(value) ? digits.data() : "null");
    }
    ObjectText &put(std::string_view key, const std::optional<std::string> &value) {
        return value ? put(key, std::string_view(*value)) : *this;
    }
    ObjectText &raw(std::string_view key, std::string_view json) {
        m_text += m_text.empty() ? "{" : ",";
        m_text += jsonString(key);
        m_text += ':';
        m_text += json;
        return *this;
    }
    [[nodiscard]] std::string text() const { return m_text + "}"; }

  private:
    std::string m_text;
};

std::string messageText(const PushedMessage &pushed) {
    const Message &m = pushed.message;
    ObjectText o;
    o.put("provider", std::string_view(pushed.provider))
        .put("id", std::string_view(m.id))
        .put("ts", m.ts)
        .put("project", std::string_view(m.project))
        .put("input", m.tokens.input)
        .put("output", m.tokens.output)
        .put("cw5m", m.tokens.cacheWrite5m)
        .put("cw1h", m.tokens.cacheWrite1h)
        .put("cr", m.tokens.cacheRead)
        .put("session", m.session)
        .put("model", m.model)
        .put("family", m.family);
    if (!pushed.account.empty())
        o.put("account", std::string_view(pushed.account));
    return o.text();
}

std::string readingText(const Reading &r) {
    ObjectText o;
    o.put("provider", std::string_view(r.provider))
        .put("ts", r.ts)
        .put("source", std::string_view(r.source))
        .put("window", std::string_view(r.window))
        .put("percent", r.percent)
        .put("resetsAt", r.resetsAt)
        .put("session", std::string_view(r.session))
        .put("account", std::string_view(r.account));
    return o.text();
}

template <typename T, typename Write> std::string listText(const std::vector<T> &items, Write write) {
    std::string text = "[";
    for (const T &item : items) {
        if (text.size() > 1)
            text += ',';
        text += write(item);
    }
    return text + "]";
}
}  // namespace

std::string pushText(const IngestBatch &batch) {
    ObjectText o;
    o.put("machine", std::string_view(batch.machine))
        .raw("messages", listText(batch.messages, messageText))
        .raw("readings", listText(batch.readings, readingText));
    return o.text();
}

Outcome pushOutcome(long status, std::string_view body) {
    const Json json(body);
    if (status == 200 && json.root()["ok"].isTrue())
        return {};
    const std::string reason = json.root()["error"].text();
    return Outcome::failure("The hub refused the push (HTTP " + std::to_string(status) + ")"
                            + (reason.empty() ? "" : ": " + reason));
}
}
