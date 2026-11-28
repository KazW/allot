#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

// Whether allot is connected to the coding agent: the MCP server (so every
// session gets allot's tools and skill), the hook that enforces budgets, and
// the status line that records the plan's readings.
struct SetupStatus {
    bool mcp = false;
    bool hook = false;
    bool statusLine = false;
    QString otherStatusLine;  // a status line that isn't allot's
    [[nodiscard]] bool connected() const { return mcp && hook && statusLine; }
    [[nodiscard]] QJsonObject toJson() const;
};

struct SetupRequest {
    QString binary;                  // the allot executable the hook, status line and MCP server run
    bool replaceStatusLine = false;  // swap a status line that isn't allot's
};

struct SetupResult {
    QString error;     // empty on success
    QStringList done;  // what changed, one sentence each
    [[nodiscard]] bool ok() const { return error.isEmpty(); }
};

// Connects allot to the agent, and takes it away again.
class AgentSetup {
  public:
    virtual ~AgentSetup() = default;
    [[nodiscard]] virtual SetupStatus status() const = 0;
    virtual SetupResult connect(const SetupRequest &request) = 0;
    virtual SetupResult disconnect() = 0;
};
