#include "accounts.h"

#include "paths.h"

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
        path = defaultHome ? Paths::claudeState() : home + "/.claude.json";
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

QString Accounts::planName(const QJsonObject &account, const QString &fallback) {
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
    static const QHash<QString, QString> types{{"claude_pro", "Pro"},   {"claude_max", "Max"},
                                               {"claude_team", "Team"}, {"claude_enterprise", "Enterprise"}};
    const QString type = account.value("organizationType").toString();
    if (types.contains(type))
        return types.value(type);
    return renamed(fallback);
}

Accounts Accounts::load() {
    Accounts a;
    QFile file(Paths::omarchyAccounts());
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject registry = QJsonDocument::fromJson(file.readAll()).object();
        a.m_active = registry.value("active").toString();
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
            a.m_accounts.append(account);
        }
    }
    if (a.m_accounts.isEmpty())
        a.m_accounts.append({"main", "Main", Paths::claudeDir(), planName(profile(Paths::claudeDir(), true)), true});
    return a;
}

Account Accounts::get(const QString &id) const {
    for (const auto &account : m_accounts)
        if (account.id == id)
            return account;
    return {};
}

QString Accounts::primary() const {
    for (const auto &account : m_accounts)
        if (account.primary)
            return account.id;
    return m_accounts.isEmpty() ? QStringLiteral("main") : m_accounts.first().id;
}

QString Accounts::forHome(const QString &home) const {
    if (home.isEmpty())
        return primary();
    const QString wanted = canonical(home);
    for (const auto &account : m_accounts)
        if (canonical(account.home) == wanted)
            return account.id;
    return {};
}

QString Accounts::current() const {
    for (const char *name : {"CLAUDE_CONFIG_DIR", "OMARCHY_AGENT_CLAUDE_HOME"}) {
        if (qEnvironmentVariableIsSet(name)) {
            const QString id = forHome(qEnvironmentVariable(name));
            if (!id.isEmpty())
                return id;
        }
    }
    return primary();
}

QString Accounts::forCommandLine() const {
    if (qEnvironmentVariableIsSet("CLAUDE_CONFIG_DIR") || qEnvironmentVariableIsSet("OMARCHY_AGENT_CLAUDE_HOME"))
        return current();
    return active();
}

QHash<QString, QVector<Accounts::Span>> Accounts::sessionSpans() const {
    QHash<QString, QVector<Span>> spans;
    for (const auto &account : m_accounts) {
        const QDir dir(account.home + "/session-env");
        for (const QFileInfo &entry : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QDateTime born = entry.birthTime();
            if (!born.isValid())
                born = entry.lastModified();
            spans[entry.fileName()].append({born.toMSecsSinceEpoch(), account.id});
        }
    }
    for (auto &list : spans)
        std::sort(list.begin(), list.end(), [](const Span &a, const Span &b) { return a.since < b.since; });
    return spans;
}

QString Accounts::attribute(const QVector<Span> &spans, qint64 ts, const QString &fallback) {
    if (spans.isEmpty())
        return fallback;
    QString account = spans.first().account;
    for (const auto &span : spans)
        if (span.since <= ts)
            account = span.account;
    return account;
}
