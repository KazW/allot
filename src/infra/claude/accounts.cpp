#include "infra/claude/accounts.h"

#include "infra/claude/paths.h"
#include "qtstd.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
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
    // A legacy profile inside the home wins; otherwise the state file of the login.
    if (!QFileInfo::exists(path) && defaultHome)
        path = home == ClaudePaths::seatedHome() ? ClaudePaths::seatedState() : ClaudePaths::state();
    else if (!QFileInfo::exists(path))
        path = home + "/.claude.json";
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

namespace {
// Where an account's login is. Omarchy 4.6 and later seat one account's
// login in the home every session starts in and keep the others where they
// were (the primary's in a home of its own); before that, the primary's was
// always there.
QString loginHome(const Account &account, bool seating, const std::string &seated) {
    if (!seating)
        return account.home.empty() ? ClaudePaths::seatedHome() : toQt(account.home);
    if (account.id == seated)
        return ClaudePaths::seatedHome();
    if (account.primary)
        return ClaudePaths::parkedPrimaryHome();
    return account.home.empty() ? ClaudePaths::seatedHome() : toQt(account.home);
}

std::vector<Account> readAccounts(const QJsonArray &entries) {
    std::vector<Account> list;
    list.reserve(static_cast<std::size_t>(entries.size()));
    for (const auto &value : entries) {
        const QJsonObject o = value.toObject();
        const Account account{toStd(o.value("id").toString()), toStd(o.value("label").toString()),
                              toStd(o.value("home").toString()), toStd(o.value("plan").toString()),
                              o.value("primary").toBool()};
        if (!account.id.empty())
            list.push_back(account);
    }
    return list;
}
}

Accounts ClaudeAccounts::accounts() const {
    std::vector<Account> list;
    QString active;
    bool seating = false;
    QString seatedKey;
    QFile file(ClaudePaths::omarchyAccounts());
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonObject registry = QJsonDocument::fromJson(file.readAll()).object();
        active = registry.value("active").toString();
        list = readAccounts(registry.value("accounts").toArray());
        // A registry without the key is from before accounts were seated: the
        // home every session starts in is the primary's.
        seating = registry.contains("seated");
        seatedKey = registry.value("seated").toString();
    }
    // A key naming no account seats the primary, as Omarchy reads it.
    const std::string seated = seating ? Accounts(list, {}, toStd(seatedKey)).seated() : std::string();
    for (Account &account : list) {
        const QString home = loginHome(account, seating, seated);
        // The login in the shared home keeps its profile in ~/.claude.json.
        const bool defaultHome = home == ClaudePaths::seatedHome();
        account.home = toStd(home);
        // The registry's plan is from when the account was added, so it
        // misses upgrades; Claude Code keeps its profile current.
        account.plan = toStd(planName(profile(home, defaultHome), toQt(account.plan)));
    }
    if (list.empty())
        list.push_back(
            {"main", "Main", toStd(ClaudePaths::dir()), toStd(planName(profile(ClaudePaths::dir(), true))), true});
    return {list, toStd(active), seated};
}

std::string ClaudeAccounts::forHome(const Accounts &accounts, const QString &home) {
    // An empty home is the one every session starts in, which holds the seated login.
    if (home.isEmpty())
        return accounts.seated();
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
    return known.seated();
}

std::string ClaudeAccounts::commandLineAccount() const {
    if (qEnvironmentVariableIsSet("CLAUDE_CONFIG_DIR") || qEnvironmentVariableIsSet("OMARCHY_AGENT_CLAUDE_HOME"))
        return currentAccount();
    return accounts().active();
}

namespace {
// The home each account has in the registry (those that have one): where its
// sessions ran before its login was seated in the shared home.
std::vector<std::pair<std::string, QString>> registryHomes() {
    std::vector<std::pair<std::string, QString>> homes;
    QFile file(ClaudePaths::omarchyAccounts());
    if (!file.open(QIODevice::ReadOnly))
        return homes;
    const auto entries = QJsonDocument::fromJson(file.readAll()).object().value("accounts").toArray();
    for (const Account &account : readAccounts(entries))
        if (!account.home.empty())
            homes.emplace_back(account.id, toQt(account.home));
    return homes;
}

// Each session folder under a home's session-env, as a span for the account.
void addSpans(std::map<std::string, std::vector<SessionSpan>> &spans, const QString &home, const std::string &account,
              bool seatedHome) {
    const QDir dir(home + "/session-env");
    const auto entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &entry : entries) {
        QDateTime born = entry.birthTime();
        if (!born.isValid())
            born = entry.lastModified();
        spans[toStd(entry.fileName())].push_back({born.toMSecsSinceEpoch(), account, seatedHome});
    }
}
}

std::map<std::string, std::vector<SessionSpan>> ClaudeAccounts::sessionSpans() const {
    std::map<std::string, std::vector<SessionSpan>> spans;
    const Accounts known = accounts();
    const auto &all = known.all();
    // An account has its login's home and, once seated elsewhere, the home
    // the registry gave it, which still holds its older sessions. No
    // directory is read twice.
    QSet<QString> scanned;
    for (const auto &account : all) {
        scanned.insert(canonical(toQt(account.home)));
        addSpans(spans, toQt(account.home), account.id, known.seating() && account.id == known.seated());
    }
    for (const auto &[id, home] : registryHomes()) {
        if (!scanned.contains(canonical(home))) {
            scanned.insert(canonical(home));
            addSpans(spans, home, id, false);
        }
    }
    for (auto &entry : spans)
        std::sort(entry.second.begin(), entry.second.end(),
                  [](const SessionSpan &a, const SessionSpan &b) { return a.since < b.since; });
    return spans;
}

std::int64_t ClaudeAccounts::primaryParkedAt() const {
    // The folder is made the first time the primary's login moves out.
    const QFileInfo parked(ClaudePaths::parkedPrimaryHome());
    if (!parked.isDir())
        return 0;
    const QDateTime born = parked.birthTime().isValid() ? parked.birthTime() : parked.lastModified();
    return born.toMSecsSinceEpoch();
}
