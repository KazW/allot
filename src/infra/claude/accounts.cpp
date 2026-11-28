#include "infra/claude/accounts.h"

#include "infra/claude/paths.h"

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
    QVector<Account> list;
    QString active;
    QFile file(ClaudePaths::omarchyAccounts());
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject registry = QJsonDocument::fromJson(file.readAll()).object();
        active = registry.value("active").toString();
        for (const auto &value : registry.value("accounts").toArray()) {
            const QJsonObject o = value.toObject();
            Account account{o.value("id").toString(), o.value("label").toString(), o.value("home").toString(),
                            o.value("plan").toString(), o.value("primary").toBool()};
            if (account.id.isEmpty())
                continue;
            // The primary account keeps the login where the CLI put it.
            const bool defaultHome = account.home.isEmpty();
            if (defaultHome)
                account.home = QDir::homePath() + "/.claude";
            // The registry's plan is from when the account was added, so it
            // misses upgrades; Claude Code keeps its profile current.
            account.plan = planName(profile(account.home, defaultHome), account.plan);
            list.append(account);
        }
    }
    if (list.isEmpty())
        list.append({"main", "Main", ClaudePaths::dir(), planName(profile(ClaudePaths::dir(), true)), true});
    return {list, active};
}

QString ClaudeAccounts::forHome(const Accounts &accounts, const QString &home) {
    if (home.isEmpty())
        return accounts.primary();
    const QString wanted = canonical(home);
    for (const auto &account : accounts.all())
        if (canonical(account.home) == wanted)
            return account.id;
    return {};
}

QString ClaudeAccounts::currentAccount() const {
    const Accounts known = accounts();
    for (const char *name : {"CLAUDE_CONFIG_DIR", "OMARCHY_AGENT_CLAUDE_HOME"}) {
        if (qEnvironmentVariableIsSet(name)) {
            const QString id = forHome(known, qEnvironmentVariable(name));
            if (!id.isEmpty())
                return id;
        }
    }
    return known.primary();
}

QString ClaudeAccounts::commandLineAccount() const {
    if (qEnvironmentVariableIsSet("CLAUDE_CONFIG_DIR") || qEnvironmentVariableIsSet("OMARCHY_AGENT_CLAUDE_HOME"))
        return currentAccount();
    return accounts().active();
}

QHash<QString, QVector<SessionSpan>> ClaudeAccounts::sessionSpans() const {
    QHash<QString, QVector<SessionSpan>> spans;
    for (const auto &account : accounts().all()) {
        const QDir dir(account.home + "/session-env");
        for (const QFileInfo &entry : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QDateTime born = entry.birthTime();
            if (!born.isValid())
                born = entry.lastModified();
            spans[entry.fileName()].append({born.toMSecsSinceEpoch(), account.id});
        }
    }
    for (auto &list : spans)
        std::sort(list.begin(), list.end(),
                  [](const SessionSpan &a, const SessionSpan &b) { return a.since < b.since; });
    return spans;
}
