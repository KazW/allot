#include "infra/claude/setup.h"

#include "infra/claude/accounts.h"
#include "infra/claude/hookinput.h"
#include "infra/claude/paths.h"
#include "qtstd.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

namespace {
QJsonObject readJson(const QString &path, bool *ok = nullptr, QString *error = nullptr) {
    QFile file(path);
    if (ok)
        *ok = true;
    if (!file.exists())
        return {};
    QJsonParseError parse;
    QJsonDocument doc;
    if (file.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = file.readAll();
        // A failed read is unreadable, not empty (a zero-size file can fail too).
        if (file.error() == QFileDevice::NoError) {
            if (bytes.trimmed().isEmpty())
                return {};  // an empty file is an empty object
            doc = QJsonDocument::fromJson(bytes, &parse);
        }
    }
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
    const auto groupList = settings.value("hooks").toObject().value("UserPromptSubmit").toArray();
    return std::any_of(groupList.begin(), groupList.end(), [](const QJsonValue &group) {
        const auto hookList = group.toObject().value("hooks").toArray();
        return std::any_of(hookList.begin(), hookList.end(), [](const QJsonValue &hook) {
            return isAllot(hook.toObject().value("command").toString(), " hook");
        });
    });
}

QString quoted(const QString &path) { return path.contains(' ') ? "'" + path + "'" : path; }

// Each account keeps its own user-scope MCP servers in its .claude.json
// (the primary one beside ~/.claude), so allot is registered once per account.
// Whether the account's login is in the shared home, which Claude Code runs
// with no configuration directory given and keeps ~/.claude.json for.
bool inSharedHome(const Account &account) {
    return QDir::cleanPath(toQt(account.home)) == QDir::cleanPath(ClaudePaths::seatedHome());
}

QString stateFile(const Account &account) {
    return inSharedHome(account) ? ClaudePaths::seatedState() : toQt(account.home) + "/.claude.json";
}

QStringList accountsWithoutMcp() {
    const Accounts accounts = ClaudeAccounts().accounts();
    QStringList missing;
    const auto &accountList = accounts.all();
    for (const auto &account : accountList)
        if (!readJson(stateFile(account)).value("mcpServers").toObject().contains("allot"))
            missing << toQt(account.id);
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
    const QString path = ClaudePaths::settings();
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

SetupStatus ClaudeSetup::status() const {
    const QJsonObject settings = readJson(ClaudePaths::settings());
    const bool hook = hasHook(settings);
    const QString statusLine = settings.value("statusLine").toObject().value("command").toString();
    const bool ours = isAllot(statusLine, " statusline");
    const QString other = !statusLine.isEmpty() && !ours ? statusLine : QString();
    const bool mcp = accountsWithoutMcp().isEmpty();

    SetupStatus s;
    s.parts.push_back({"mcp", "MCP server", mcp ? "registered (user scope)" : "not registered", mcp, false, {}});
    s.parts.push_back({"hook", "Budget hook", hook ? "installed" : "not installed", hook, false, {}});
    s.parts.push_back({"statusLine", "Status line",
                       ours              ? "allot"
                       : other.isEmpty() ? "none"
                                         : toStd("another: " + other),
                       ours, true, toStd(other)});
    return s;
}

SessionEvent ClaudeSetup::sessionEvent(const std::string &payload) const {
    return ClaudeHook::parse(QJsonDocument::fromJson(QByteArray::fromStdString(payload)).object());
}

std::string ClaudeSetup::hookReply(const std::string & /*payload*/, const HookVerdict &verdict) {
    if (!verdict.blocked.empty()) {
        return QJsonDocument(QJsonObject{{"decision", "block"}, {"reason", "allot: " + toQt(verdict.blocked)}})
            .toJson(QJsonDocument::Compact)
            .toStdString();
    }
    if (verdict.nearing.empty())
        return {};
    const QString context = QStringLiteral("allot: %1. Prefer the cheaper approach and tell the user before "
                                           "large work.")
                                .arg(toQt(verdict.nearing));
    return QJsonDocument(QJsonObject{{"hookSpecificOutput", QJsonObject{{"hookEventName", "UserPromptSubmit"},
                                                                        {"additionalContext", context}}}})
        .toJson(QJsonDocument::Compact)
        .toStdString();
}

namespace {
bool partDone(const SetupStatus &status, const char *id) {
    const SetupPart *part = status.part(id);
    return part != nullptr && part->done;
}

bool setUp(const ClaudeSetup &claude, const QString &binary, bool replaceStatusLine, QString *error,
           QStringList *done) {
    const SetupStatus before = claude.status();
    const SetupPart *foreign = before.part("statusLine");
    if (foreign && !foreign->other.empty() && !replaceStatusLine) {
        *error = QStringLiteral("Claude Code already has a status line (%1). allot reads the plan's usage through "
                                "its own, so run `allot claude setup --replace-statusline` to swap it")
                     .arg(toQt(foreign->other));
        return false;
    }

    if (!partDone(before, "mcp")) {
        const Accounts accounts = ClaudeAccounts().accounts();
        const auto withoutMcp = accountsWithoutMcp();
        for (const QString &id : withoutMcp) {
            const Account account = accounts.get(toStd(id));
            if (!runClaude({"mcp", "add", "--scope", "user", "allot", "--", binary, "mcp"}, error,
                           inSharedHome(account) ? QString() : toQt(account.home)))
                return false;
            done->append(
                QStringLiteral("Registered the allot MCP server for every %1 session").arg(toQt(account.label)));
        }
    }

    bool ok = true;
    QJsonObject settings = readJson(ClaudePaths::settings(), &ok, error);
    if (!ok)
        return false;
    bool changed = false;
    if (!partDone(before, "hook")) {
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
    if (!partDone(before, "statusLine")) {
        settings.insert("statusLine",
                        QJsonObject{{"type", "command"}, {"command", quoted(binary) + " statusline"}, {"padding", 0}});
        changed = true;
        done->append("Set allot as Claude Code's status line");
    }
    return !changed || writeSettings(settings, error);
}

bool removeMcp(QString *error, QStringList *done) {
    const Accounts accounts = ClaudeAccounts().accounts();
    const QStringList missing = accountsWithoutMcp();
    const auto &all = accounts.all();
    return std::all_of(all.begin(), all.end(), [&](const auto &account) {
        if (missing.contains(toQt(account.id)))
            return true;
        if (!runClaude({"mcp", "remove", "--scope", "user", "allot"}, error,
                       inSharedHome(account) ? QString() : toQt(account.home)))
            return false;
        done->append(QStringLiteral("Removed the allot MCP server from %1").arg(toQt(account.label)));
        return true;
    });
}

// The hook groups without allot's hook; a group left with no hooks goes.
QJsonArray groupsWithoutAllot(const QJsonArray &groupList) {
    QJsonArray kept;
    for (const auto &group : groupList) {
        QJsonArray inner;
        const auto hookList = group.toObject().value("hooks").toArray();
        for (const auto &hook : hookList)
            if (!isAllot(hook.toObject().value("command").toString(), " hook"))
                inner.append(hook);
        if (!inner.isEmpty()) {
            QJsonObject g = group.toObject();
            g.insert("hooks", inner);
            kept.append(g);
        }
    }
    return kept;
}

void removeHook(QJsonObject *settings) {
    QJsonObject hooks = settings->value("hooks").toObject();
    const QJsonArray kept = groupsWithoutAllot(hooks.value("UserPromptSubmit").toArray());
    if (kept.isEmpty())
        hooks.remove("UserPromptSubmit");
    else
        hooks.insert("UserPromptSubmit", kept);
    if (hooks.isEmpty())
        settings->remove("hooks");
    else
        settings->insert("hooks", hooks);
}

bool takeDown(const ClaudeSetup &claude, QString *error, QStringList *done) {
    const SetupStatus before = claude.status();
    if (!removeMcp(error, done))
        return false;
    bool ok = true;
    QJsonObject settings = readJson(ClaudePaths::settings(), &ok, error);
    if (!ok)
        return false;
    bool changed = false;
    if (partDone(before, "hook")) {
        removeHook(&settings);
        changed = true;
        done->append("Removed the budget hook");
    }
    if (partDone(before, "statusLine")) {
        settings.remove("statusLine");
        changed = true;
        done->append("Removed allot's status line");
    }
    return !changed || writeSettings(settings, error);
}
}

namespace {
SetupResult resultOf(bool ok, const QString &error, const QStringList &done) {
    SetupResult result;
    if (!ok) {
        // A failure always says why, so that an empty error means success.
        result.error = toStd(error.isEmpty() ? QStringLiteral("Setup failed") : error);
        return result;
    }
    for (const QString &line : done)
        result.done.push_back(toStd(line));
    return result;
}
}

SetupResult ClaudeSetup::connect(const SetupRequest &request) {
    QString error;
    QStringList done;
    const bool ok = setUp(*this, toQt(request.binary), request.replaceExisting, &error, &done);
    return resultOf(ok, error, done);
}

SetupResult ClaudeSetup::disconnect() {
    QString error;
    QStringList done;
    const bool ok = takeDown(*this, &error, &done);
    return resultOf(ok, error, done);
}
