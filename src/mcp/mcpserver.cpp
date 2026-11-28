#include "mcp/mcpserver.h"

#include "infra/claude/accounts.h"
#include "domain/budgets.h"
#include "infra/paths.h"
#include "infra/claude/readings.h"
#include "app/report.h"
#include "infra/claude/scanner.h"
#include "infra/sqlite/store.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTextStream>
#include <cstdio>
#include <iostream>
#include <string>
#include <utility>

namespace {
const char *const SkillUri = "skill://budget/SKILL.md";
// 2026-07-28 is the revision that carries the skills extension; older
// revisions are still answered for clients that negotiate with initialize.
const QStringList &versions() {
    static const QStringList all{"2026-07-28", "2025-11-25", "2025-06-18", "2025-03-26"};
    return all;
}
const char *const Instructions =
    "allot tracks this machine's Claude Code usage per project folder and the budget (share of the Claude plan) "
    "the user gave each. Check budget_status before large work; stop when a project is over its budget.";
}

McpServer::McpServer(QString directory) : m_directory(std::move(directory)) {
    QFile skill(":/skill/budget/SKILL.md");
    if (skill.open(QIODevice::ReadOnly))
        m_skill = skill.readAll();
}

QJsonObject McpServer::capabilities() {
    return {{"tools", QJsonObject{}},
            {"resources", QJsonObject{}},
            {"extensions", QJsonObject{{"io.modelcontextprotocol/skills", QJsonObject{}}}}};
}

QJsonObject McpServer::result(const QJsonValue &id, const QJsonObject &result) const {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
}

QJsonObject McpServer::error(const QJsonValue &id, int code, const QString &message) const {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", code}, {"message", message}}}};
}

QJsonObject McpServer::skillEntry() const {
    const QString digest = "sha256:" + QCryptographicHash::hash(m_skill, QCryptographicHash::Sha256).toHex();
    return {{"uri", SkillUri},
            {"frontmatter", QJsonObject{{"name", "budget"},
                                        {"description", "Check this project's share of the Claude plan before starting "
                                                        "large work, and stop when allot says the project is over its "
                                                        "budget. Use at the start of any multi-step task, before "
                                                        "spawning subagents, and whenever the user asks how much "
                                                        "usage is left."}}},
            {"resources", QJsonArray{QJsonObject{{"uri", SkillUri}, {"digest", digest}, {"size", m_skill.size()}}}}};
}

namespace {
QJsonObject toolSchema(const QJsonObject &properties) {
    return {{"type", "object"}, {"properties", properties}, {"additionalProperties", false}};
}

QJsonObject text(const QJsonObject &payload, bool isError = false) {
    return {{"content", QJsonArray{QJsonObject{
                            {"type", "text"},
                            {"text", QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Indented))}}}},
            {"structuredContent", payload},
            {"isError", isError}};
}
}

QJsonObject McpServer::callTool(const QString &name, const QJsonObject &arguments, bool *isError) {
    *isError = false;
    Store store;
    if (!store.ok()) {
        *isError = true;
        return {{"error", store.error()}};
    }
    Scanner(store, Paths::claudeProjects()).scanAll();
    Readings::importOmarchy(store, Accounts::load().primary());
    Budgets budgets;
    QString problem;
    if (!budgets.load(&problem)) {
        *isError = true;
        return {{"error", problem}};
    }
    // Claude Code starts the server with the session's CLAUDE_CONFIG_DIR.
    const Report report =
        Reports::build(store, budgets, QDateTime::currentMSecsSinceEpoch(), Accounts::load().current());

    if (name == "budget_status") {
        const QString directory = arguments.value("directory").toString(m_directory);
        const ProjectUsage *p = report.find(directory);
        QJsonObject out{{"directory", directory},
                        {"plan", QJsonObject{{"weekly", Report::windowJson(report.weekly)},
                                             {"session", Report::windowJson(report.session)},
                                             {"fable", Report::windowJson(report.fable)}}}};
        if (!p) {
            out.insert("project", QJsonValue());
            out.insert("state", "none");
            out.insert("note", "No Claude Code usage recorded for this directory yet, and no budget set.");
            return out;
        }
        out.insert("project", Report::projectJson(*p));
        out.insert("state", p->state());
        double remaining = -1;
        for (const WindowUsage *u : {&p->weekly, &p->session, &p->fable})
            if (u->budget >= 0 && u->percent >= 0) {
                const double left = std::max(0.0, u->budget - u->percent);
                remaining = remaining < 0 ? left : std::min(remaining, left);
            }
        out.insert("remaining", remaining < 0 ? QJsonValue() : QJsonValue(std::round(remaining * 100) / 100));
        return out;
    }
    if (name == "usage_report")
        return report.toJson();
    *isError = true;
    return {{"error", "Unknown tool " + name}};
}

QJsonObject McpServer::handle(const QJsonObject &request) {
    QJsonObject response = dispatch(request);
    // 2026-07-28 is stateless: each request names its protocol version in
    // _meta, and every result carries the server's identity and how long it
    // may be cached. Claude Code only asks a server for skills once it has
    // seen results in this shape.
    const QString version = request.value("params")
                                .toObject()
                                .value("_meta")
                                .toObject()
                                .value("io.modelcontextprotocol/protocolVersion")
                                .toString();
    const bool stateless = request.value("method").toString() == "server/discover" || version >= versions().first();
    if (stateless && response.contains("result")) {
        QJsonObject result = response.value("result").toObject();
        QJsonObject meta = result.value("_meta").toObject();
        meta.insert("io.modelcontextprotocol/serverInfo",
                    QJsonObject{{"name", "allot"}, {"version", QCoreApplication::applicationVersion()}});
        result.insert("_meta", meta);
        result.remove("serverInfo");
        if (!result.contains("resultType"))
            result.insert("resultType", "complete");
        if (!result.contains("ttlMs"))
            result.insert("ttlMs", 0);
        if (!result.contains("cacheScope"))
            result.insert("cacheScope", "private");
        response.insert("result", result);
    }
    return response;
}

QJsonObject McpServer::dispatch(const QJsonObject &request) {
    const QString method = request.value("method").toString();
    const QJsonValue id = request.value("id");
    const QJsonObject params = request.value("params").toObject();
    if (!request.contains("id"))
        return {};  // A notification.

    const QJsonObject info{{"name", "allot"}, {"title", "allot"}, {"version", QCoreApplication::applicationVersion()}};
    if (method == "initialize") {
        const QString wanted = params.value("protocolVersion").toString();
        return result(id, {{"protocolVersion", versions().contains(wanted) ? wanted : versions().first()},
                           {"capabilities", capabilities()},
                           {"serverInfo", info},
                           {"instructions", Instructions}});
    }
    if (method == "server/discover")
        return result(id, {{"supportedVersions", QJsonArray::fromStringList(versions())},
                           {"capabilities", capabilities()},
                           {"serverInfo", info},
                           {"instructions", Instructions}});
    if (method == "ping")
        return result(id, {});

    if (method == "tools/list") {
        const QJsonObject directory{{"type", "string"},
                                    {"description", "A project directory; defaults to the session's project"}};
        return result(
            id,
            {{"tools",
              QJsonArray{
                  QJsonObject{
                      {"name", "budget_status"},
                      {"title", "Project budget status"},
                      {"description",
                       "How much of the Claude plan this project has used this week and this "
                       "5-hour session (and of Fable's own weekly allowance), its budgets, and whether it is ok, near, or over."},
                      {"inputSchema", toolSchema({{"directory", directory}})},
                      {"annotations", QJsonObject{{"readOnlyHint", true}}}},
                  QJsonObject{{"name", "usage_report"},
                              {"title", "Usage by project"},
                              {"description",
                               "Every project's estimated share of the plan's weekly and session limits, "
                               "with token counts by kind and model."},
                              {"inputSchema", toolSchema({})},
                              {"annotations", QJsonObject{{"readOnlyHint", true}}}}}}});
    }
    if (method == "tools/call") {
        bool isError = false;
        const QJsonObject payload =
            callTool(params.value("name").toString(), params.value("arguments").toObject(), &isError);
        return result(id, text(payload, isError));
    }

    if (method == "skills/list")
        return result(id, {{"resultType", "complete"},
                           {"skills", QJsonArray{skillEntry()}},
                           {"ttlMs", 60000},
                           {"cacheScope", "public"}});
    if (method == "skills/get") {
        if (params.value("uri").toString() != SkillUri)
            return error(id, -32602, "Unknown skill " + params.value("uri").toString());
        return result(id, {{"resultType", "complete"}, {"skill", skillEntry()}});
    }
    if (method == "resources/list")
        return result(id, {{"resources", QJsonArray{QJsonObject{{"uri", SkillUri},
                                                                {"name", "budget"},
                                                                {"title", "allot budget skill"},
                                                                {"mimeType", "text/markdown"},
                                                                {"size", m_skill.size()}}}}});
    if (method == "resources/templates/list")
        return result(id, {{"resourceTemplates", QJsonArray{}}});
    if (method == "resources/read") {
        if (params.value("uri").toString() != SkillUri)
            return error(id, -32002, "Resource not found: " + params.value("uri").toString());
        return result(id, {{"contents", QJsonArray{QJsonObject{{"uri", SkillUri},
                                                               {"mimeType", "text/markdown"},
                                                               {"text", QString::fromUtf8(m_skill)}}}}});
    }
    return error(id, -32601, "Method not found: " + method);
}

int McpServer::run() {
    // ALLOT_MCP_LOG=<file> records the conversation, for diagnosing a client.
    QFile log(qEnvironmentVariable("ALLOT_MCP_LOG"));
    if (!log.fileName().isEmpty() && !log.open(QIODevice::Append))
        QTextStream(stderr) << "allot mcp: can't write " << log.fileName() << "\n";
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty())
            continue;
        if (log.isOpen())
            log.write("> " + QByteArray::fromStdString(line) + "\n"), log.flush();
        QJsonParseError parse;
        const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(line), &parse);
        QJsonObject response;
        if (parse.error != QJsonParseError::NoError || !doc.isObject())
            response = error(QJsonValue(), -32700, "Parse error");
        else
            response = handle(doc.object());
        if (response.isEmpty())
            continue;
        const QByteArray out = QJsonDocument(response).toJson(QJsonDocument::Compact) + "\n";
        if (log.isOpen())
            log.write("< " + out), log.flush();
        // A client that went away shows as the end of its input on the next read.
        static_cast<void>(std::fwrite(out.constData(), 1, static_cast<size_t>(out.size()), stdout));
        static_cast<void>(std::fflush(stdout));
    }
    return 0;
}
