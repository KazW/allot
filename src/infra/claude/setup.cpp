#include "infra/claude/setup.h"

#include "infra/claude/accounts.h"
#include "infra/paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>

namespace {
QJsonObject readJson(const QString &path, bool *ok = nullptr, QString *error = nullptr) {
    QFile file(path);
    if (ok)
        *ok = true;
    if (!file.exists())
        return {};
    QJsonParseError parse;
    const QJsonDocument doc =
        file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll(), &parse) : QJsonDocument();
    if (doc.isNull() || !doc.isObject()) {
        if (ok)
            *ok = false;
        if (error)
            *error = QStringLiteral("%1 isn't readable JSON, so allot left it alone").arg(path);
    }
    return doc.object();
}

bool isAllot(const QString &command, const char *subcommand) {
    return command.contains("allot") && command.trimmed().endsWith(QLatin1String(subcommand));
}

bool hasHook(const QJsonObject &settings) {
    for (const auto &group : settings.value("hooks").toObject().value("UserPromptSubmit").toArray())
        for (const auto &hook : group.toObject().value("hooks").toArray())
            if (isAllot(hook.toObject().value("command").toString(), " hook"))
                return true;
    return false;
}

QString quoted(const QString &path) { return path.contains(' ') ? "'" + path + "'" : path; }

// Each account keeps its own user-scope MCP servers in its .claude.json
// (the primary one beside ~/.claude), so allot is registered once per account.
QString stateFile(const Account &account, const QString &primary) {
    return account.id == primary ? Paths::claudeState() : account.home + "/.claude.json";
}

QStringList accountsWithoutMcp() {
    const Accounts accounts = ClaudeAccounts().accounts();
    QStringList missing;
    for (const auto &account : accounts.all())
        if (!readJson(stateFile(account, accounts.primary())).value("mcpServers").toObject().contains("allot"))
            missing << account.id;
    return missing;
}

bool runClaude(const QStringList &args, QString *error, const QString &configDir = {}) {
    const QString claude = ClaudeSetup::claudeBinary();
    if (claude.isEmpty()) {
        *error = "The claude command isn't on PATH, so the MCP server couldn't be registered";
        return false;
    }
    QProcess p;
    if (!configDir.isEmpty()) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("CLAUDE_CONFIG_DIR", configDir);
        p.setProcessEnvironment(env);
    }
    p.start(claude, args);
    if (!p.waitForFinished(30000) || p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        *error = QStringLiteral("claude %1 failed: %2")
                     .arg(args.join(' '), QString::fromUtf8(p.readAllStandardError()).trimmed());
        return false;
    }
    return true;
}

bool writeSettings(const QJsonObject &settings, QString *error) {
    const QString path = Paths::claudeSettings();
    // One backup of the settings as they were before allot first touched
    // them, never overwritten.
    const QString backup = path + ".allot-backup";
    if (QFile::exists(path) && !QFile::exists(backup))
        QFile::copy(path, backup);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(settings).toJson(QJsonDocument::Indented)) < 0
        || !file.commit()) {
        *error = QStringLiteral("Can't write %1").arg(path);
        return false;
    }
    return true;
}
}

QString ClaudeSetup::claudeBinary() {
    const QString overridden = qEnvironmentVariable("ALLOT_CLAUDE_BIN");
    return overridden.isEmpty() ? QStandardPaths::findExecutable("claude") : overridden;
}

QJsonObject SetupStatus::toJson() const {
    return {{"connected", connected()},
            {"mcp", mcp},
            {"hook", hook},
            {"statusLine", statusLine},
            {"otherStatusLine", otherStatusLine.isEmpty() ? QJsonValue() : QJsonValue(otherStatusLine)}};
}

SetupStatus ClaudeSetup::status() const {
    SetupStatus s;
    const QJsonObject settings = readJson(Paths::claudeSettings());
    s.hook = hasHook(settings);
    const QString statusLine = settings.value("statusLine").toObject().value("command").toString();
    s.statusLine = isAllot(statusLine, " statusline");
    if (!statusLine.isEmpty() && !s.statusLine)
        s.otherStatusLine = statusLine;
    s.mcp = accountsWithoutMcp().isEmpty();
    return s;
}

namespace {
bool setUp(const ClaudeSetup &claude, const QString &binary, bool replaceStatusLine, QString *error,
           QStringList *done) {
    const SetupStatus before = claude.status();
    if (!before.otherStatusLine.isEmpty() && !replaceStatusLine) {
        *error = QStringLiteral("Claude Code already has a status line (%1). allot reads the plan's usage through "
                                "its own, so run `allot claude setup --replace-statusline` to swap it")
                     .arg(before.otherStatusLine);
        return false;
    }

    if (!before.mcp) {
        const Accounts accounts = ClaudeAccounts().accounts();
        for (const QString &id : accountsWithoutMcp()) {
            const Account account = accounts.get(id);
            if (!runClaude({"mcp", "add", "--scope", "user", "allot", "--", binary, "mcp"}, error,
                           id == accounts.primary() ? QString() : account.home))
                return false;
            done->append(QStringLiteral("Registered the allot MCP server for every %1 session").arg(account.label));
        }
    }

    bool ok = true;
    QJsonObject settings = readJson(Paths::claudeSettings(), &ok, error);
    if (!ok)
        return false;
    bool changed = false;
    if (!before.hook) {
        QJsonObject hooks = settings.value("hooks").toObject();
        QJsonArray groups = hooks.value("UserPromptSubmit").toArray();
        groups.append(QJsonObject{
            {"hooks",
             QJsonArray{QJsonObject{{"type", "command"}, {"command", quoted(binary) + " hook"}, {"timeout", 10}}}}});
        hooks.insert("UserPromptSubmit", groups);
        settings.insert("hooks", hooks);
        changed = true;
        done->append("Added the budget hook to Claude Code's settings");
    }
    if (!before.statusLine) {
        settings.insert("statusLine",
                        QJsonObject{{"type", "command"}, {"command", quoted(binary) + " statusline"}, {"padding", 0}});
        changed = true;
        done->append("Set allot as Claude Code's status line");
    }
    return !changed || writeSettings(settings, error);
}

bool takeDown(const ClaudeSetup &claude, QString *error, QStringList *done) {
    const SetupStatus before = claude.status();
    const Accounts accounts = ClaudeAccounts().accounts();
    const QStringList missing = accountsWithoutMcp();
    for (const auto &account : accounts.all()) {
        if (missing.contains(account.id))
            continue;
        if (!runClaude({"mcp", "remove", "--scope", "user", "allot"}, error,
                       account.id == accounts.primary() ? QString() : account.home))
            return false;
        done->append(QStringLiteral("Removed the allot MCP server from %1").arg(account.label));
    }
    bool ok = true;
    QJsonObject settings = readJson(Paths::claudeSettings(), &ok, error);
    if (!ok)
        return false;
    bool changed = false;
    if (before.hook) {
        QJsonObject hooks = settings.value("hooks").toObject();
        QJsonArray kept;
        for (const auto &group : hooks.value("UserPromptSubmit").toArray()) {
            QJsonArray inner;
            for (const auto &hook : group.toObject().value("hooks").toArray())
                if (!isAllot(hook.toObject().value("command").toString(), " hook"))
                    inner.append(hook);
            if (!inner.isEmpty()) {
                QJsonObject g = group.toObject();
                g.insert("hooks", inner);
                kept.append(g);
            }
        }
        if (kept.isEmpty())
            hooks.remove("UserPromptSubmit");
        else
            hooks.insert("UserPromptSubmit", kept);
        if (hooks.isEmpty())
            settings.remove("hooks");
        else
            settings.insert("hooks", hooks);
        changed = true;
        done->append("Removed the budget hook");
    }
    if (before.statusLine) {
        settings.remove("statusLine");
        changed = true;
        done->append("Removed allot's status line");
    }
    return !changed || writeSettings(settings, error);
}
}

SetupResult ClaudeSetup::connect(const SetupRequest &request) {
    SetupResult result;
    if (!setUp(*this, request.binary, request.replaceStatusLine, &result.error, &result.done))
        return result;
    result.error.clear();
    return result;
}

SetupResult ClaudeSetup::disconnect() {
    SetupResult result;
    if (!takeDown(*this, &result.error, &result.done))
        return result;
    result.error.clear();
    return result;
}
