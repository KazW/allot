#pragma once

#include "domain/integration.h"

#include <QJsonObject>
#include <QString>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

// agy calls its PreInvocation hook before every model call, not once per
// prompt, and an injected message stays in the conversation. So the hook
// answers only the first call of a turn with a block, and a call in the
// middle of a turn with at most one short warning. Everything about which
// call is the first is decided here, from what the payload carries.
namespace AgyHook {
// What a payload says about the call. Unverified (docs/antigravity.md
// section 6): invocationNum may be absent, 0-based or 1-based, and
// lastUserInput may be too, so each is optional and the rules below work
// with either.
struct Call {
    std::string conversation;      // conversationId; empty when the payload has none
    bool subagent = false;         // rootConversationId names another conversation
    std::string input;             // a digest of lastUserInput, never the text itself
    std::int64_t invocation = -1;  // invocationNum; -1 when absent
};

// What was noted of the conversation's last call.
struct Mark {
    std::string input;
    std::int64_t invocation = -1;
    bool warned = false;  // the turn already got a message from the hook
};

enum class Phase : std::uint8_t { First, Later };

struct Answer {
    std::string json;     // what to print; empty prints nothing
    bool warned = false;  // the mark to keep: the turn has had its message
};

Call parse(const QJsonObject &payload);

// The first call of a turn: a subagent's never is (it runs inside its
// parent's turn); with no note, invocationNum 0 or 1, or any call when it is
// absent and the payload names its conversation; with a note, a different
// lastUserInput, or an invocationNum that did not rise.
Phase phaseOf(const Call &call, const std::optional<Mark> &previous);

// PreInvocation's output: the first call of a turn is terminated when blocked
// and told the near-budget message otherwise; a later call is told once.
Answer answer(Phase phase, bool warnedBefore, const HookVerdict &verdict);

// The note to keep after a call.
Mark markOf(const Call &call, bool warned);

// The notes, one small file per conversation under allot's state directory
// (named by a digest of the id), dropped a week after their last call.
class Marks {
  public:
    explicit Marks(QString directory) : m_directory(std::move(directory)) {}
    [[nodiscard]] std::optional<Mark> find(const std::string &conversation) const;
    [[nodiscard]] bool save(const std::string &conversation, const Mark &mark) const;

  private:
    [[nodiscard]] QString fileOf(const std::string &conversation) const;
    void prune() const;
    QString m_directory;
};
}
