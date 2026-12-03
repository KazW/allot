#pragma once

#include "domain/session.h"

#include <string>
#include <vector>

// One thing allot sets up in the coding agent: a server for its tools, a hook
// that enforces budgets, a status line that records the plan's readings.
struct SetupPart {
    std::string id;     // the key it has in the JSON: "hook"
    std::string label;  // what to call it: "Budget hook"
    std::string state;  // where it stands, in a few words: "installed"
    bool done = false;
    // Whether something else of the same kind can be in its place, which
    // setup only replaces when asked; then other says what.
    bool replaceable = false;
    std::string other;
};

// Whether allot is connected to the coding agent.
struct SetupStatus {
    std::vector<SetupPart> parts;
    // False when allot can't set the agent up at all (yet), so there is nothing to offer or nag about.
    bool available = true;
    [[nodiscard]] bool connected() const;
    [[nodiscard]] const SetupPart *part(const std::string &id) const;
};

struct SetupRequest {
    std::string binary;            // the allot executable the hook, status line and server run
    bool replaceExisting = false;  // take the place of something else that does a part's job
};

struct SetupResult {
    std::string error;              // empty on success
    std::vector<std::string> done;  // what changed, one sentence each
    [[nodiscard]] bool ok() const { return error.empty(); }
};

// What the hook found for the session's project, as sentences: why it must not
// go on (empty when it may), and what to say short of that (empty when
// nothing is near).
struct HookVerdict {
    std::string blocked;
    std::string nearing;
};

// Connects allot to the agent, takes it away again, and understands what the
// agent tells a hook or the status line.
class Integration {
  public:
    Integration() = default;
    Integration(const Integration &) = delete;
    Integration &operator=(const Integration &) = delete;
    Integration(Integration &&) = delete;
    Integration &operator=(Integration &&) = delete;
    virtual ~Integration() = default;
    [[nodiscard]] virtual SetupStatus status() const = 0;
    virtual SetupResult connect(const SetupRequest &request) = 0;
    virtual SetupResult disconnect() = 0;
    // What the agent pipes to its hook or status line (the text it sent), as
    // the event it is.
    [[nodiscard]] virtual SessionEvent sessionEvent(const std::string &payload) const = 0;
    // What the hook writes back to the agent, in the agent's own format, for
    // the payload it was called with and the verdict on its project; empty
    // when there is nothing to say. An agent that calls its hook more often
    // than once per prompt decides here which call may block. Not const: it
    // may keep a note of the turn it saw.
    [[nodiscard]] virtual std::string hookReply(const std::string &payload, const HookVerdict &verdict) = 0;
};
