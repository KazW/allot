#include "infra/claude/accounts.h"

#include "infra/claude/paths.h"
#include "qtstd.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace {
QString canonical(const QString &path) {
    const QString c = QFileInfo(path).canonicalFilePath();
    return c.isEmpty() ? QDir::cleanPath(path) : c;
}

// Claude Code's profile for a login: ~/.claude.json for the default home,
// <home>/.claude.json for one it runs with CLAUDE_CONFIG_DIR, or a legacy
// .config.json inside the home.
QJsonObject profile(const QString &home, bool defaultHome) {
    QString path = home + "/.config.json";
    if (!QFileInfo::exists(path))
        path = defaultHome ? ClaudePaths::state() : home + "/.claude.json";
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object().value("oauthAccount").toObject();
}

// Labels from before the rename, as Omarchy's registry may still hold them.
QString renamed(const QString &plan) {
    if (plan.contains("20x", Qt::CaseInsensitive))
        return "Ultra";
    if (plan.contains("Max 5x", Qt::CaseInsensitive))
        return "Max";
    return plan;
}
}

QString ClaudeAccounts::planName(const QJsonObject &account, const QString &fallback) {
    const QString display = account.value("planDisplayName").toString().trimmed();
    if (!display.isEmpty())
        return display.left(40);
    // The tier names the plan's ceiling; the subscription can lag it (the
    // login keeps the plan it was minted with after an upgrade).
    QString tier = account.value("userRateLimitTier").toString();
    if (tier.isEmpty())
        tier = account.value("organizationRateLimitTier").toString();
    if (tier.contains("max_20x"))
        return "Ultra";
    if (tier.contains("max_5x"))
        return "Max";
    static const QHash<QString, QString> types{
        {"claude_pro", "Pro"}, {"claude_max", "Max"}, {"claude_team", "Team"}, {"claude_enterprise", "Enterprise"}};
    const QString type = account.value("organizationType").toString();
    if (types.contains(type))
        return types.value(type);
    return renamed(fallback);
}

Accounts ClaudeAccounts::accounts() const {
    std::vector<Account> list;
    QString active;
    QFile file(ClaudePaths::omarchyAccounts());
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject registry = QJsonDocument::fromJson(file.readAll()).object();
        active = registry.value("active").toString();
        const auto valueList = registry.value("accounts").toArray();
        for (const auto &value : valueList) {
            const QJsonObject o = value.toObject();
            Account account{toStd(o.value("id").toString()), toStd(o.value("label").toString()),
                            toStd(o.value("home").toString()), toStd(o.value("plan").toString()),
                            o.value("primary").toBool()};
            if (account.id.empty())
                continue;
            // The primary account keeps the login where the CLI put it.
            const bool defaultHome = account.home.empty();
            if (defaultHome)
                account.home = toStd(QDir::homePath() + "/.claude");
            // The registry's plan is from when the account was added, so it
            // misses upgrades; Claude Code keeps its profile current.
            account.plan = toStd(planName(profile(toQt(account.home), defaultHome), toQt(account.plan)));
            list.push_back(account);
        }
    }
    if (list.empty())
        list.push_back(
            {"main", "Main", toStd(ClaudePaths::dir()), toStd(planName(profile(ClaudePaths::dir(), true))), true});
    return {list, toStd(active)};
}

std::string ClaudeAccounts::forHome(const Accounts &accounts, const QString &home) {
    if (home.isEmpty())
        return accounts.primary();
    const QString wanted = canonical(home);
    const auto &all = accounts.all();
    const auto found = std::find_if(all.cbegin(), all.cend(), [&wanted](const Account &account) {
        return canonical(toQt(account.home)) == wanted;
    });
    return found != all.cend() ? found->id : std::string();
}

std::string ClaudeAccounts::currentAccount() const {
    const Accounts known = accounts();
    for (const char *name : {"CLAUDE_CONFIG_DIR", "OMARCHY_AGENT_CLAUDE_HOME"}) {
        if (qEnvironmentVariableIsSet(name)) {
            const std::string id = forHome(known, qEnvironmentVariable(name));
            if (!id.empty())
                return id;
        }
    }
    return known.primary();
}

std::string ClaudeAccounts::commandLineAccount() const {
    if (qEnvironmentVariableIsSet("CLAUDE_CONFIG_DIR") || qEnvironmentVariableIsSet("OMARCHY_AGENT_CLAUDE_HOME"))
        return currentAccount();
    return accounts().active();
}

std::map<std::string, std::vector<SessionSpan>> ClaudeAccounts::sessionSpans() const {
    std::map<std::string, std::vector<SessionSpan>> spans;
    const auto all = accounts().all();
    for (const auto &account : all) {
        const QDir dir(toQt(account.home) + "/session-env");
        const auto entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &entry : entries) {
            QDateTime born = entry.birthTime();
            if (!born.isValid())
                born = entry.lastModified();
            spans[toStd(entry.fileName())].push_back({born.toMSecsSinceEpoch(), account.id});
        }
    }
    for (auto &entry : spans)
        std::sort(entry.second.begin(), entry.second.end(),
                  [](const SessionSpan &a, const SessionSpan &b) { return a.since < b.since; });
    return spans;
}
