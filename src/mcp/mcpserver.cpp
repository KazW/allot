#include "mcp/mcpserver.h"

#include "app/budgetrules.h"
#include "app/reportservice.h"
#include "domain/budgets.h"
#include "domain/week.h"
#include "infra/paths.h"
#include "infra/system/zone.h"
#include "runtime.h"
#include "qtstd.h"
#include "reportjson.h"
#include "rulingtext.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTextStream>
#include <QTimeZone>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <limits>
#include <optional>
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

// "weekly, daily and monthly": the provider's limits in a sentence.
QString limitNames(const ProviderInfo &info) {
    QStringList names;
    names.reserve(static_cast<qsizetype>(info.windows.size()));
    for (const WindowSpec &w : info.windows)
        names << toQt(w.limitName);
    const QString last = names.takeLast();
    return names.isEmpty() ? last : names.join(", ") + " and " + last;
}

// "`weekly.percent` / `session.percent`": a field of every window.
QString fields(const ProviderInfo &info, const QString &field) {
    QStringList each;
    each.reserve(static_cast<qsizetype>(info.windows.size()));
    for (const WindowSpec &w : info.windows)
        each << toQt(w.id) + "." + field;
    return each.join("` / `");
}

QString instructions(const ProviderInfo &info) {
    return "allot tracks this machine's " + toQt(info.name) + " usage per project folder and the budget (share of the "
           + toQt(info.planName)
           + ") the user gave each. Check budget_status before large work; stop when the project is "
           + "blocked (budget_status.blocked): over its budget, or the plan's reserve is reached and it is not a "
           + "reserve user.";
}

// The skill is a template over the provider's declaration: no window is named in it.
QByteArray skillFor(const ProviderInfo &info, QString text) {
    QStringList hints;
    for (const WindowSpec &w : info.windows)
        if (!w.hint.empty())
            hints << "- `" + toQt(w.id) + "`: " + toQt(w.limitName) + ", " + toQt(w.hint) + ".";
    text.replace("@PLAN@", toQt(info.planName));
    text.replace("@AGENT@", toQt(info.name));
    text.replace("@LIMITS@", limitNames(info));
    text.replace("@PERCENTS@", fields(info, "percent"));
    text.replace("@BUDGETS@", fields(info, "budget"));
    text.replace("@HINTS@", hints.join("\n"));
    text.replace("@FIRST@", toQt(info.primary().id));
    return text.toUtf8();
}
}

McpServer::McpServer(QString directory, QString providerId)
    : m_providerId(std::move(providerId)), m_info(Runtime(m_providerId).info()), m_directory(std::move(directory)),
      m_instructions(instructions(m_info)) {
    QFile skill(":/skill/budget/SKILL.md");
    if (skill.open(QIODevice::ReadOnly))
        m_skill = skillFor(m_info, QString::fromUtf8(skill.readAll()));
}

QJsonObject McpServer::capabilities() {
    return {{"tools", QJsonObject{}},
            {"resources", QJsonObject{}},
            {"extensions", QJsonObject{{"io.modelcontextprotocol/skills", QJsonObject{}}}}};
}

QJsonObject McpServer::result(const QJsonValue &id, const QJsonObject &payload) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", payload}};
}

QJsonObject McpServer::error(const QJsonValue &id, int code, const QString &message) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", code}, {"message", message}}}};
}

QJsonObject McpServer::skillEntry() const {
    const QString digest = "sha256:" + QCryptographicHash::hash(m_skill, QCryptographicHash::Sha256).toHex();
    return {
        {"uri", SkillUri},
        {"frontmatter",
         QJsonObject{
             {"name", "budget"},
             {"description",
              "Check this project's share of the " + toQt(m_info.planName)
                  + " before starting large work, and stop when allot says the project is blocked "
                    "(over its budget, or the plan's reserve is reached and it is not a reserve user). Use at the start of any multi-step task, before "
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

// The `week` argument as a week to report: a whole number or a date string.
std::optional<WeekRequest> weekFromArgument(const QJsonValue &value) {
    const double number = value.toDouble();
    const bool whole = value.isDouble() && number == std::floor(number) && number >= std::numeric_limits<int>::min()
                       && number <= std::numeric_limits<int>::max();
    if (!value.isString() && !whole)
        return std::nullopt;
    return Weeks::parse((value.isString() ? value.toString() : QString::number(static_cast<int>(number))).toStdString(),
                        SystemZone());
}

// The report of a past week, or the error for a bad week; nothing when the
// week asked for is this one.
std::optional<QJsonObject> pastWeekReport(Runtime &runtime, const Budgets &budgets, const QJsonValue &value,
                                          bool *isError) {
    const auto week = weekFromArgument(value);
    if (!week) {
        *isError = true;
        return QJsonObject{{"error", "week is 0 for this week, -1 for last week, -2 for the one before, or a date "
                                     "like 2026-11-24 for the week holding it"}};
    }
    if (week->current())
        return std::nullopt;
    const WeekReport past = runtime.weeks().build(budgets, {runtime.provider().accounts().currentAccount(), *week});
    *isError = !past.ok();
    return past.ok() ? weekReportJson(past) : QJsonObject{{"error", toQt(past.error)}};
}

}  // namespace

QJsonObject McpServer::budgetStatus(const Report &report, const QString &directory) const {
    const ProjectUsage *p = report.find(toStd(directory));
    QJsonObject plan = windowsJson(report);
    QJsonObject out{{"directory", directory}, {"plan", plan}};
    if (!p) {
        out.insert("project", QJsonValue());
        out.insert("state", "none");
        out.insert("note", "No " + toQt(m_info.name) + " usage recorded for this directory yet, and no budget set.");
        return out;
    }
    out.insert("project", projectJson(report, *p));
    out.insert("state", toQt(p->state()));
    const double remaining = p->remaining();
    out.insert("remaining", remaining < 0 ? QJsonValue() : QJsonValue(std::round(remaining * 100) / 100));
    // Which rule holds the project where it is near or over a limit: its
    // own budget, the default budget, or the plan's reserve.
    QJsonArray rules;
    bool blocked = false;
    const auto rList = BudgetRules::judge(m_info, report, *p);
    for (const Ruling &r : rList) {
        blocked = blocked || r.blocked;
        rules.append(QJsonObject{{"rule", rulingRule(r)},
                                 {"window", toQt(r.window)},
                                 {"blocked", r.blocked},
                                 {"measure", rulingMeasure(r)},
                                 {"advice", rulingAdvice(r)}});
    }
    out.insert("rules", rules);
    out.insert("blocked", blocked);
    return out;
}

QJsonObject McpServer::callTool(const QString &name, const QJsonObject &arguments, bool *isError) {
    *isError = false;
    Runtime runtime(m_providerId);
    if (!runtime.open()) {
        *isError = true;
        return {{"error", runtime.error()}};
    }
    runtime.sync().refresh();
    Budgets budgets;
    if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok()) {
        *isError = true;
        return {{"error", toQt(loaded.error)}};
    }
    // The agent starts the server in the session's environment, which names the account.
    if (name == "usage_report" && arguments.contains("week"))
        if (const std::optional<QJsonObject> past = pastWeekReport(runtime, budgets, arguments.value("week"), isError))
            return *past;
    ReportRequest request;
    request.account = runtime.provider().accounts().currentAccount();
    // A folder with no usage yet is held to the default budget and the reserve.
    if (name == "budget_status" && (budgets.defaultBudget().isSet() || budgets.reserve().isSet()))
        request.directories = {
            runtime.provider().projects().canonical(toStd(arguments.value("directory").toString(m_directory)))};
    const Report report = runtime.reports().build(budgets, request);

    if (name == "budget_status")
        return budgetStatus(report, arguments.value("directory").toString(m_directory));
    if (name == "usage_report")
        return reportJson(report);
    *isError = true;
    return {{"error", "Unknown tool " + name}};
}

QJsonObject McpServer::handle(const QJsonObject &request) {
    QJsonObject response = dispatch(request);
    // 2026-07-28 is stateless: each request names its protocol version in
    // _meta, and every result carries the server's identity and how long it
    // may be cached. A client only asks a server for skills once it has
    // seen results in this shape.
    const QString version = request.value("params")
                                .toObject()
                                .value("_meta")
                                .toObject()
                                .value("io.modelcontextprotocol/protocolVersion")
                                .toString();
    const bool stateless = request.value("method").toString() == "server/discover" || version >= versions().first();
    if (stateless && response.contains("result")) {
        QJsonObject payload = response.value("result").toObject();
        QJsonObject meta = payload.value("_meta").toObject();
        meta.insert("io.modelcontextprotocol/serverInfo",
                    QJsonObject{{"name", "allot"}, {"version", QCoreApplication::applicationVersion()}});
        payload.insert("_meta", meta);
        payload.remove("serverInfo");
        if (!payload.contains("resultType"))
            payload.insert("resultType", "complete");
        if (!payload.contains("ttlMs"))
            payload.insert("ttlMs", 0);
        if (!payload.contains("cacheScope"))
            payload.insert("cacheScope", "private");
        response.insert("result", payload);
    }
    return response;
}

QJsonArray McpServer::toolList() const {
    const QJsonObject weekArgument{{"type", QJsonArray{"integer", "string"}},
                                   {"description",
                                    "A week gone by: 0 is this week, -1 last week, -2 the one before, or a date like "
                                    "2026-11-24 for the week holding it. Weeks follow the account's own reset times."}};
    const QJsonObject directory{{"type", "string"},
                                {"description", "A project directory; defaults to the session's project"}};
    return QJsonArray{QJsonObject{{"name", "budget_status"},
                                  {"title", "Project budget status"},
                                  {"description", "How much of the " + toQt(m_info.planName)
                                                      + " this project has used in " + limitNames(m_info)
                                                      + " windows, its budgets, and whether it is ok, near, or over."},
                                  {"inputSchema", toolSchema({{"directory", directory}})},
                                  {"annotations", QJsonObject{{"readOnlyHint", true}}}},
                      QJsonObject{{"name", "usage_report"},
                                  {"title", "Usage by project"},
                                  {"description", "Every project's estimated share of the plan's " + limitNames(m_info)
                                                      + " limits, with token counts by kind and model. With week, "
                                                        "an earlier week instead (usage only, no budgets)."},
                                  {"inputSchema", toolSchema({{"week", weekArgument}})},
                                  {"annotations", QJsonObject{{"readOnlyHint", true}}}}};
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
                           {"instructions", m_instructions}});
    }
    if (method == "server/discover")
        return result(id, {{"supportedVersions", QJsonArray::fromStringList(versions())},
                           {"capabilities", capabilities()},
                           {"serverInfo", info},
                           {"instructions", m_instructions}});
    if (method == "ping")
        return result(id, {});

    if (method == "tools/list")
        return result(id, {{"tools", toolList()}});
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
