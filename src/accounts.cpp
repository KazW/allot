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
            if (account.home.isEmpty())
                account.home = QDir::homePath() + "/.claude";
            a.m_accounts.append(account);
        }
    }
    if (a.m_accounts.isEmpty())
        a.m_accounts.append({"main", "Main", Paths::claudeDir(), {}, true});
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
