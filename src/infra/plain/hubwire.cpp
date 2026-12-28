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
// How many bytes the UTF-8 character at the start of a text takes; 0 when it isn't one.
std::size_t characterAt(std::string_view text) {
    const auto byte = [text](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte(0);
    if (lead < 0x80)
        return 1;
    if (lead < 0xC2 || lead > 0xF4)
        return 0;
    const std::size_t size = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    if (text.size() < size)
        return 0;
    for (std::size_t i = 1; i < size; ++i)
        if ((byte(i) & 0xC0U) != 0x80)
            return 0;
    // Written longer than it need be, half of a pair, or past the last character.
    const unsigned char next = byte(1);
    const bool wrong = (lead == 0xE0 && next < 0xA0) || (lead == 0xED && next > 0x9F) || (lead == 0xF0 && next < 0x90)
                       || (lead == 0xF4 && next > 0x8F);
    return wrong ? 0 : size;
}

// The text with every byte that isn't UTF-8 replaced: the hub refuses a push
// that has one, so it would never get past it.
std::string validText(std::string_view text) {
    std::string valid;
    valid.reserve(text.size());
    // loop bound: each pass takes at least one byte off the text
    while (!text.empty()) {
        const std::size_t size = characterAt(text);
        if (size == 0)
            valid += "\xEF\xBF\xBD";
        else
            valid += text.substr(0, size);
        text.remove_prefix(size == 0 ? 1 : size);
    }
    return valid;
}

// Writes one object, member by member.
class ObjectText {
  public:
    ObjectText &put(std::string_view key, std::string_view value) { return raw(key, jsonString(validText(value))); }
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

// Which run a record belongs to: what is known of it, and no member at all
// when nothing is.
void putAttribution(ObjectText &record, const UsageAttribution &known) {
    if (known.empty())
        return;
    ObjectText o;
    const auto put = [&o](std::string_view key, const std::string &value) {
        if (!value.empty())
            o.put(key, std::string_view(value));
    };
    put("agentId", known.agentId);
    put("runtime", known.runtime);
    put("flowTeamId", known.flowTeamId);
    put("flowProjectId", known.flowProjectId);
    put("flowInstanceId", known.flowInstanceId);
    put("flowWorkItemId", known.flowWorkItemId);
    put("flowWorkerRunId", known.flowWorkerRunId);
    put("turnId", known.turnId);
    record.raw("attribution", o.text());
}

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
    putAttribution(o, pushed.attribution);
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

std::string limitText(const LimitEvent &l) {
    ObjectText o;
    o.put("provider", std::string_view(l.provider))
        .put("account", std::string_view(l.account))
        .put("ts", l.ts)
        .put("session", std::string_view(l.session))
        .put("model", std::string_view(l.model))
        .put("code", std::string_view(l.code));
    if (l.retryAt > 0)
        o.put("retryAt", l.retryAt);
    if (l.resetsAt > 0)
        o.put("resetsAt", l.resetsAt);
    putAttribution(o, l.attribution);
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
    // Without a name, the hub takes the machine's from its certificate.
    if (!batch.machine.empty())
        o.put("machine", std::string_view(batch.machine));
    o.raw("messages", listText(batch.messages, messageText)).raw("readings", listText(batch.readings, readingText));
    if (!batch.limits.empty())
        o.raw("limits", listText(batch.limits, limitText));
    return o.text();
}

Outcome pushOutcome(long status, std::string_view body, bool limits) {
    const Json json(body);
    if (status == 200 && json.root()["ok"].isTrue()) {
        if (limits && !json.root()["limits"].isNumber())
            return Outcome::failure("The hub is too old to take limits; they are kept until it is updated");
        return {};
    }
    const std::string reason = json.root()["error"].text();
    return Outcome::failure("The hub refused the push (HTTP " + std::to_string(status) + ")"
                            + (reason.empty() ? "" : ": " + reason));
}
}
