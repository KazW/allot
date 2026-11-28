#pragma once

#include <QJsonObject>
#include <QString>

// Connects allot to Claude Code: the MCP server at user scope (so every
// session gets allot's tools and its skill), the UserPromptSubmit hook that
// enforces budgets, and the status line that records the plan's readings.
namespace ClaudeSetup {
struct Status {
    bool mcp = false;
    bool hook = false;
    bool statusLine = false;
    QString otherStatusLine;  // a status line that isn't allot's
    [[nodiscard]] bool connected() const { return mcp && hook && statusLine; }
    [[nodiscard]] QJsonObject toJson() const;
};

Status status();
// binary is the allot executable the hook, status line, and MCP server run.
// An existing status line that isn't allot's is only replaced when asked.
bool setup(const QString &binary, bool replaceStatusLine, QString *error, QStringList *done);
bool remove(QString *error, QStringList *done);
// The claude CLI, from PATH or ALLOT_CLAUDE_BIN (tests point it at a fake).
QString claudeBinary();
}
