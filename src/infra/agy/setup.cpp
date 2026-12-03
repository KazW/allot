#include "infra/agy/setup.h"

#include "infra/agy/hook.h"
#include "infra/agy/jsonfile.h"
#include "infra/agy/paths.h"
#include "infra/agy/projects.h"
#include "infra/agy/provider.h"
#include "infra/paths.h"
#include "qtstd.h"
#include "skilltext.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>

namespace {
constexpr qsizetype MaxWorkspaces = 32;
constexpr qint64 MaxSkillBytes = 1024LL * 1024;
const char *const HookKey = "allot";
const char *const HookEvent = "PreInvocation";
const char *const ServerKey = "allot";
const char *const SkillName = "allot-budget";

// The hook runs through `sh -c`, so a path with anything odd in it is quoted.
QString quoted(const QString &path) {
    const auto plain = [](QChar c) { return c.isLetterOrNumber() || QStringLiteral("_./+=:,@%-").contains(c); };
    if (!path.isEmpty() && std::all_of(path.begin(), path.end(), plain))
        return path;
    return "'" + QString(path).replace("'", "'\\''") + "'";
}

// Whether a command line starts with allot's own executable (by name, wherever
// it lives), quoted or not as setup writes it.
bool runsAllot(const QString &executable) {
    QString path = executable.trimmed();
    if (path.size() > 1 && path.startsWith('\'') && path.endsWith('\''))
        path = path.mid(1, path.size() - 2).replace("'\\''", "'");
    return QFileInfo(path).fileName() == QLatin1String("allot");
}

bool isAllotHook(const QJsonValue &entry) {
    const QString suffix = QStringLiteral(" hook --provider agy");
    const QString command = entry.toObject().value("command").toString().trimmed();
    return command.endsWith(suffix) && runsAllot(command.chopped(suffix.size()));
}

QJsonArray hookEntries(const QJsonObject &hooks) { return hooks.value(HookKey).toObject().value(HookEvent).toArray(); }

bool hasHook(const QJsonObject &hooks) {
    const QJsonArray entries = hookEntries(hooks);
    return std::any_of(entries.begin(), entries.end(), isAllotHook);
}

// Ours when it runs `allot mcp --provider agy`, whatever the path to allot.
bool isAllotServer(const QJsonObject &server) {
    const QJsonArray args = server.value("args").toArray();
    return runsAllot(server.value("command").toString()) && args.size() == 3 && args.at(0) == "mcp"
           && args.at(1) == "--provider" && args.at(2) == "agy";
}

QJsonObject servers(const QJsonObject &config) { return config.value("mcpServers").toObject(); }

bool hasServer(const QJsonObject &config) {
    return servers(config).contains(ServerKey) && isAllotServer(servers(config).value(ServerKey).toObject());
}

QString skillFile() { return AgyPaths::skillFolder() + "/SKILL.md"; }

// The skill as agy reads it: the budget skill for this provider, named like
// the folder it lives in.
QByteArray skillText() {
    QByteArray text = budgetSkill(AgyProvider::describe());
    text.replace("\nname: budget\n", QByteArray("\nname: ") + SkillName + "\n");
    return text;
}

bool isAllotSkill(const QByteArray &text) { return text.startsWith(QByteArray("---\nname: ") + SkillName + "\n"); }

QByteArray readSkill() {
    QFile file(skillFile());
    return file.open(QIODevice::ReadOnly) ? file.read(MaxSkillBytes) : QByteArray();
}

bool writeSkill(const QByteArray &text, QString *error) {
    QDir().mkpath(AgyPaths::skillFolder());
    QSaveFile file(skillFile());
    if (!file.open(QIODevice::WriteOnly) || file.write(text) < 0 || !file.commit()) {
        *error = QStringLiteral("Can't write %1").arg(skillFile());
        return false;
    }
    return true;
}

SetupResult failed(const QString &error) { return {toStd(error), {}}; }
}

SetupStatus AgySetup::status() const {
    const bool hook = hasHook(AgyJson::load(AgyPaths::hooks()).object);
    const QJsonObject config = AgyJson::load(AgyPaths::mcpConfig()).object;
    const bool server = hasServer(config);
    const bool other = !server && servers(config).contains(ServerKey);
    const bool skill = isAllotSkill(readSkill());
    SetupStatus s;
    s.parts = {{"hook", "Budget hook", hook ? "installed" : "not installed", hook, false, {}},
               {"server",
                "MCP server",
                server  ? "registered"
                : other ? "another server is named allot"
                        : "not registered",
                server,
                false,
                {}},
               {"skill", "Budget skill", skill ? "installed" : "not installed", skill, false, {}}};
    return s;
}

namespace {
// Everything setup would change, worked out before anything is written, so a
// file allot can't read or a name that is taken stops it with nothing done.
struct Plan {
    QJsonObject hooks, config;
    bool hook = false, server = false, skill = false;
    bool skillUpdate = false;
};

QString planFrom(Plan *plan) {
    const AgyJson::Loaded hooks = AgyJson::load(AgyPaths::hooks());
    const AgyJson::Loaded config = AgyJson::load(AgyPaths::mcpConfig());
    if (!hooks.error.isEmpty())
        return hooks.error;
    if (!config.error.isEmpty())
        return config.error;
    plan->hooks = hooks.object;
    plan->config = config.object;

    const QJsonValue owned = hooks.object.value(HookKey);
    const QJsonValue event = owned.toObject().value(HookEvent);
    const bool strange = (!owned.isUndefined() && !owned.isObject()) || (!event.isUndefined() && !event.isArray());
    if (strange)
        return QStringLiteral("%1 has an \"%2\" entry allot doesn't understand, so it left it alone")
            .arg(AgyPaths::hooks(), HookKey);
    plan->hook = !hasHook(hooks.object);

    const QJsonValue listed = config.object.value("mcpServers");
    if (!listed.isUndefined() && !listed.isObject())
        return QStringLiteral("%1 has an \"mcpServers\" entry that isn't an object, so allot left it alone")
            .arg(AgyPaths::mcpConfig());
    const QJsonObject all = servers(config.object);
    if (all.contains(ServerKey) && !hasServer(config.object))
        return QStringLiteral("agy already has an MCP server named allot that isn't allot's. Remove it from %1 "
                              "first")
            .arg(AgyPaths::mcpConfig());
    plan->server = !hasServer(config.object);

    const QByteArray current = readSkill();
    if (QFile::exists(skillFile()) && !isAllotSkill(current))
        return QStringLiteral("%1 exists and isn't allot's skill, so allot left it alone").arg(skillFile());
    const QByteArray text = skillText();
    if (text.isEmpty())
        return QStringLiteral("The budget skill isn't in this build of allot");
    plan->skill = current != text;
    plan->skillUpdate = plan->skill && !current.isEmpty();
    return {};
}

void addHook(const QString &binary, QJsonObject *hooks) {
    QJsonObject own = hooks->value(HookKey).toObject();
    QJsonArray entries = own.value(HookEvent).toArray();
    entries.append(
        QJsonObject{{"type", "command"}, {"command", quoted(binary) + " hook --provider agy"}, {"timeout", 10}});
    own.insert(HookEvent, entries);
    hooks->insert(HookKey, own);
}

void addServer(const QString &binary, QJsonObject *config) {
    QJsonObject all = servers(*config);
    all.insert(ServerKey, QJsonObject{{"command", binary},
                                      {"args", QJsonArray{"mcp", "--provider", "agy"}},
                                      {"disabled", false},
                                      {"env", QJsonObject{}}});
    config->insert("mcpServers", all);
}
}

SetupResult AgySetup::connect(const SetupRequest &request) {
    Plan plan;
    const QString binary = toQt(request.binary);
    if (const QString error = planFrom(&plan); !error.isEmpty())
        return failed(error);
    QString error;
    SetupResult result;
    if (plan.hook) {
        addHook(binary, &plan.hooks);
        if (!AgyJson::store(AgyPaths::hooks(), plan.hooks, &error))
            return failed(error);
        result.done.emplace_back("Added the budget hook to agy's hooks.json");
    }
    if (plan.server) {
        addServer(binary, &plan.config);
        if (!AgyJson::store(AgyPaths::mcpConfig(), plan.config, &error))
            return failed(error);
        result.done.emplace_back("Registered the allot MCP server with agy");
    }
    if (plan.skill) {
        if (!writeSkill(skillText(), &error))
            return failed(error);
        result.done.emplace_back(plan.skillUpdate ? "Updated the budget skill for agy"
                                                  : "Added the budget skill for agy");
    }
    return result;
}

namespace {
// The hook entries without allot's; an event or key left empty goes.
void removeHook(QJsonObject *hooks) {
    QJsonObject own = hooks->value(HookKey).toObject();
    QJsonArray kept;
    const QJsonArray entries = own.value(HookEvent).toArray();
    for (const auto &entry : entries)
        if (!isAllotHook(entry))
            kept.append(entry);
    if (kept.isEmpty())
        own.remove(HookEvent);
    else
        own.insert(HookEvent, kept);
    if (own.isEmpty())
        hooks->remove(HookKey);
    else
        hooks->insert(HookKey, own);
}

void removeServer(QJsonObject *config) {
    QJsonObject all = servers(*config);
    all.remove(ServerKey);
    if (all.isEmpty())
        config->remove("mcpServers");
    else
        config->insert("mcpServers", all);
}

bool removeSkill(QString *error) {
    if (!QFile::remove(skillFile())) {
        *error = QStringLiteral("Can't remove %1").arg(skillFile());
        return false;
    }
    // The folder goes only when allot's skill was all that was in it.
    static_cast<void>(QDir().rmdir(AgyPaths::skillFolder()));
    return true;
}
}

SetupResult AgySetup::disconnect() {
    AgyJson::Loaded hooks = AgyJson::load(AgyPaths::hooks());
    AgyJson::Loaded config = AgyJson::load(AgyPaths::mcpConfig());
    if (!hooks.error.isEmpty())
        return failed(hooks.error);
    if (!config.error.isEmpty())
        return failed(config.error);
    QString error;
    SetupResult result;
    if (hasHook(hooks.object)) {
        removeHook(&hooks.object);
        if (!AgyJson::store(AgyPaths::hooks(), hooks.object, &error))
            return failed(error);
        result.done.emplace_back("Removed the budget hook from agy");
    }
    if (hasServer(config.object)) {
        removeServer(&config.object);
        if (!AgyJson::store(AgyPaths::mcpConfig(), config.object, &error))
            return failed(error);
        result.done.emplace_back("Removed the allot MCP server from agy");
    }
    if (isAllotSkill(readSkill())) {
        if (!removeSkill(&error))
            return failed(error);
        result.done.emplace_back("Removed the budget skill from agy");
    }
    return result;
}

SessionEvent AgySetup::sessionEvent(const std::string &payload) const {
    const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(payload)).object();
    SessionEvent event;
    const QString root = o.value("rootConversationId").toString();
    event.session = toStd(root.isEmpty() ? o.value("conversationId").toString() : root);
    // Unverified: that transcriptPath is the transcript in agy's brain folder.
    // A path that isn't a file is not scanned; the daemon's scan has the usage.
    const QString transcript = o.value("transcriptPath").toString();
    if (QFileInfo(transcript).isFile())
        event.transcript = toStd(transcript);
    const QString cwd = AgyProjects::pathOf(o.value("cwd").toString());
    if (!cwd.isEmpty())
        event.directories.push_back(toStd(cwd));
    // A hook payload is outside data: only the first few workspaces count.
    const QJsonArray workspaces = o.value("workspacePaths").toArray();
    for (qsizetype i = 0; i < std::min(workspaces.size(), MaxWorkspaces); ++i) {
        const QString path = AgyProjects::pathOf(workspaces.at(i).toString());
        if (!path.isEmpty())
            event.directories.push_back(toStd(path));
    }
    return event;
}

std::string AgySetup::hookReply(const std::string &payload, const HookVerdict &verdict) {
    const AgyHook::Call call = AgyHook::parse(QJsonDocument::fromJson(QByteArray::fromStdString(payload)).object());
    const AgyHook::Marks marks(Paths::stateDir() + "/agy-turns");
    // Without a conversation id there is no note to keep or find.
    const std::optional<AgyHook::Mark> previous =
        call.conversation.empty() ? std::nullopt : marks.find(call.conversation);
    const AgyHook::Phase phase = AgyHook::phaseOf(call, previous);
    const AgyHook::Answer reply = AgyHook::answer(phase, previous && previous->warned, verdict);
    if (call.conversation.empty())
        return reply.json;
    // Without invocationNum the notes are all that tells a turn's first call
    // from its later ones: when one can't be kept, a later call would look
    // like a first and could end a turn that is running, so nothing is said.
    const bool kept = marks.save(call.conversation, AgyHook::markOf(call, reply.warned));
    return kept || call.invocation >= 0 ? reply.json : std::string();
}
