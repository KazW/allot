#pragma once

#include "domain/session.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

// One thing allot sets up in the coding agent: a server for its tools, a hook
// that enforces budgets, a status line that records the plan's readings.
struct SetupPart {
    QString id;     // the key it has in the JSON: "hook"
    QString label;  // what to call it: "Budget hook"
    QString state;  // where it stands, in a few words: "installed"
    bool done = false;
    // Whether something else of the same kind can be in its place, which
    // setup only replaces when asked; then other says what.
    bool replaceable = false;
    QString other;
};

// Whether allot is connected to the coding agent.
struct SetupStatus {
    QVector<SetupPart> parts;
    [[nodiscard]] bool connected() const;
    [[nodiscard]] const SetupPart *part(const QString &id) const;
    // "connected", and each part's id as a key with whether it is done; for a
    // replaceable part also "other<Id>": what is there instead, or null.
    [[nodiscard]] QJsonObject toJson() const;
};

struct SetupRequest {
    QString binary;                // the allot executable the hook, status line and server run
    bool replaceExisting = false;  // take the place of something else that does a part's job
};

struct SetupResult {
    QString error;     // empty on success
    QStringList done;  // what changed, one sentence each
    [[nodiscard]] bool ok() const { return error.isEmpty(); }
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
    // What the agent pipes to its hook or status line, as the event it is.
    [[nodiscard]] virtual SessionEvent sessionEvent(const QJsonObject &payload) const = 0;
};
