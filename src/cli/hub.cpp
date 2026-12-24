#include "cli/hub.h"

#include "app/budgetservice.h"
#include "budgettext.h"
#include "hubruntime.h"
#include "infra/config/budgetjson.h"
#include "infra/http/hubclient.h"
#include "runtime.h"
#include "infra/http/hubauth.h"
#include "infra/http/hubjson.h"
#include "infra/http/hubkeys.h"
#include "infra/http/hubmetrics.h"
#include "infra/http/hubpolicy.h"
#include "infra/http/hubserver.h"
#include "infra/http/oidcverifier.h"
#include "infra/http/tokencaps.h"
#include "infra/paths.h"
#include "infra/plain/huburl.h"
#include "qtstd.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace {
QTextStream &out() {
    static QTextStream s(stdout);
    return s;
}

int fail(const QString &message, bool json, int code = 1) {
    if (json)
        out() << QJsonDocument(QJsonObject{{"ok", false}, {"error", message}}).toJson(QJsonDocument::Compact)
              << Qt::endl;
    QTextStream(stderr) << "allot: " << message << Qt::endl;
    return code;
}

void printJson(const QJsonObject &o) { out() << QJsonDocument(o).toJson(QJsonDocument::Indented) << Qt::flush; }

// Takes `--NAME VALUE` out of args; empty when it isn't there.
QString takeOption(QStringList &args, const QString &name) {
    const qsizetype at = args.indexOf(name);
    if (at < 0 || at + 1 >= args.size())
        return {};
    const QString value = args.at(at + 1);
    args.remove(at, 2);
    return value;
}

// Takes every `--NAME VALUE` out of args, an empty VALUE too; none when
// the option isn't given.
std::optional<QStringList> takeOptions(QStringList &args, const QString &name) {
    std::optional<QStringList> values;
    for (qsizetype at = args.indexOf(name); at >= 0 && at + 1 < args.size(); at = args.indexOf(name)) {
        values = values.value_or(QStringList()) << args.at(at + 1);
        args.remove(at, 2);
    }
    return values;
}

QString when(std::int64_t ms) { return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toString(Qt::ISODate) : "-"; }

// `--listen HOST:PORT` (default 127.0.0.1:17300); false when it isn't one.
bool parseListen(const QString &text, HubListen *where) {
    if (text.isEmpty())
        return true;
    const qsizetype colon = text.lastIndexOf(':');
    bool number = false;
    const uint port = text.mid(colon + 1).toUInt(&number);
    if (colon < 0 || !number || port > 65535)
        return false;
    const QString host = text.left(colon).remove('[').remove(']');
    where->address = host.isEmpty() ? QHostAddress(QHostAddress::Any) : QHostAddress(host);
    where->port = static_cast<quint16>(port);
    return !where->address.isNull();
}

// Starts one listener and says where it is; false, after saying why, when it can't.
bool start(HubServer &server, const HubListen &where, const QString &callers) {
    QString problem;
    if (!server.listen(where, &problem)) {
        fail(problem, false);
        return false;
    }
    out() << "allot hub: listening on " << (where.certFile.isEmpty() ? "http" : "https") << "://"
          << where.address.toString() << ":" << server.port() << callers << Qt::endl;
    return true;
}

// The key listener; false, with the reason, when its options are wrong.
bool takeListen(QStringList &args, HubListen *where, QString *error) {
    if (!parseListen(takeOption(args, "--listen"), where)) {
        *error = QStringLiteral("--listen takes HOST:PORT, e.g. 0.0.0.0:17300");
        return false;
    }
    where->certFile = takeOption(args, "--tls-cert");
    where->keyFile = takeOption(args, "--tls-key");
    if (where->certFile.isEmpty() != where->keyFile.isEmpty()) {
        *error = QStringLiteral("--tls-cert and --tls-key go together");
        return false;
    }
    return true;
}

// The listener for client certificates, when `--mtls-listen` asks for one;
// false, with the reason, when it isn't all there.
bool takeMtls(QStringList &args, std::optional<HubListen> *mtls, QString *suffix, QString *error) {
    const QString listen = takeOption(args, "--mtls-listen");
    HubListen where;
    where.certFile = takeOption(args, "--mtls-cert");
    where.keyFile = takeOption(args, "--mtls-key");
    where.clientCaFile = takeOption(args, "--mtls-client-ca");
    *suffix = takeOption(args, "--mtls-san-suffix");
    const QStringList rest{where.certFile, where.keyFile, where.clientCaFile, *suffix};
    if (listen.isEmpty() && rest.join(QString()).isEmpty())
        return true;
    if (listen.isEmpty() || rest.contains(QString())) {
        *error = QStringLiteral("--mtls-listen, --mtls-cert, --mtls-key, --mtls-client-ca and --mtls-san-suffix"
                                " go together");
        return false;
    }
    if (!parseListen(listen, &where)) {
        *error = QStringLiteral("--mtls-listen takes HOST:PORT, e.g. 0.0.0.0:17301");
        return false;
    }
    *mtls = where;
    return true;
}

// `--NAME VALUE`, or the environment's VARIABLE when it isn't given.
QString optionOrEnv(QStringList &args, const QString &name, const char *variable) {
    const QString given = takeOption(args, name);
    return given.isEmpty() ? qEnvironmentVariable(variable).trimmed() : given;
}

// Every `--audience A[,B]` and `--audiences A,B` given, or the environment's
// when none is (one given empty is still given).
QStringList takeAudiences(QStringList &args) {
    QStringList given;
    bool supplied = false;
    for (const QString &name : {QStringLiteral("--oidc-audience"), QStringLiteral("--oidc-audiences")})
        if (const std::optional<QStringList> values = takeOptions(args, name)) {
            supplied = true;
            for (const QString &value : *values)
                given += value.split(',', Qt::SkipEmptyParts);
        }
    if (!supplied)
        given = qEnvironmentVariable("ALLOT_HUB_OIDC_AUDIENCES").split(',', Qt::SkipEmptyParts);
    QStringList audiences;
    for (const QString &audience : std::as_const(given))
        if (!audience.trimmed().isEmpty())
            audiences += audience.trimmed();
    return audiences;
}

// Where OIDC tokens that may read the pools come from, when `--oidc-issuer`
// (or ALLOT_HUB_OIDC_ISSUER) says; false, with the reason, when it isn't all
// there, the key cache would be the hub's database, or the authorities can't
// be read.
bool takeOidc(QStringList &args, const SqliteHub &hub, std::optional<OidcConfig> *oidc,
              QList<QSslCertificate> *authorities, QString *error) {
    OidcConfig config;
    config.issuer = optionOrEnv(args, "--oidc-issuer", "ALLOT_HUB_OIDC_ISSUER");
    config.audiences = takeAudiences(args);
    config.caCertFile = optionOrEnv(args, "--oidc-ca-cert", "ALLOT_HUB_OIDC_CA_CERT");
    config.jwksUrl = optionOrEnv(args, "--oidc-jwks-url", "ALLOT_HUB_OIDC_JWKS_URL");
    config.jwksCacheFile = optionOrEnv(args, "--oidc-jwks-cache", "ALLOT_HUB_OIDC_JWKS_CACHE");
    const bool rest = !config.audiences.isEmpty() || !config.caCertFile.isEmpty() || !config.jwksUrl.isEmpty()
                      || !config.jwksCacheFile.isEmpty();
    if (config.issuer.isEmpty()) {
        if (rest)
            *error = QStringLiteral("The --oidc-* options need --oidc-issuer (or ALLOT_HUB_OIDC_ISSUER)");
        return !rest;
    }
    if (config.audiences.isEmpty()) {
        *error = QStringLiteral("--oidc-issuer needs --oidc-audience (or ALLOT_HUB_OIDC_AUDIENCES)");
        return false;
    }
    // The keys decide who reads the pools: they come over HTTPS only.
    if (!oidcFetchable(QUrl(config.issuer, QUrl::StrictMode))) {
        *error = QStringLiteral("--oidc-issuer takes an https:// URL with a host");
        return false;
    }
    if (!config.jwksUrl.isEmpty() && !oidcFetchable(QUrl(config.jwksUrl, QUrl::StrictMode))) {
        *error = QStringLiteral("--oidc-jwks-url takes an https:// URL with a host");
        return false;
    }
    if (!config.jwksCacheFile.isEmpty() && hub.isDatabase(config.jwksCacheFile)) {
        *error = config.jwksCacheFile
                 + " is the hub's database (or a file SQLite keeps beside it); keep the OIDC keys in another file";
        return false;
    }
    if (!config.caCertFile.isEmpty() && !loadAuthorities(config.caCertFile, authorities, error))
        return false;
    *oidc = std::move(config);
    return true;
}

// Fetches the issuer's keys to start with, and from then on every so often.
void startOidc(OidcVerifier &verifier, const OidcConfig &config) {
    if (verifier.loadCache())
        out() << "allot hub: " << verifier.keyCount() << " OIDC keys from " << config.jwksCacheFile << Qt::endl;
    QString problem;
    if (!verifier.refresh(&problem))
        QTextStream(stderr) << "allot: can't fetch the OIDC keys yet: " << problem << Qt::endl;
    else if (!problem.isEmpty())
        QTextStream(stderr) << "allot: the OIDC keys are in, but: " << problem << Qt::endl;
    verifier.refreshPeriodically();
    out() << "allot hub: GET /v1/pools takes OIDC tokens from " << config.issuer << Qt::endl;
}

int serve(HubRuntime &runtime, QStringList args) {
    HubListen where;
    QString problem;
    if (!takeListen(args, &where, &problem))
        return fail(problem, false);
    // Metrics, on both listeners: the totals for anyone, each pool's series for a caller who may read the pools.
    const bool metrics = args.removeAll("--no-metrics") == 0;
    std::optional<HubListen> mtls;
    QString suffix;
    if (!takeMtls(args, &mtls, &suffix, &problem))
        return fail(problem, false);
    std::optional<OidcConfig> oidc;
    QList<QSslCertificate> authorities;
    if (!takeOidc(args, runtime.store(), &oidc, &authorities, &problem))
        return fail(problem, false);
    // Left out, a mistyped option would start a hub that isn't what was asked for.
    if (!args.isEmpty())
        return fail("serve doesn't take " + args.first(), false);
    HubMetrics counts;
    const KeyAuthorizer keys(runtime.store());
    HubServer server(runtime.service(), runtime.reports(), keys, &counts);
    if (metrics)
        server.serveMetrics();
    // OIDC tokens read the pools on the key listener, and nothing else anywhere.
    NetworkFetcher fetcher(authorities);
    std::unique_ptr<OidcVerifier> verifier;
    std::unique_ptr<OidcAuthorizer> readers;
    if (oidc) {
        verifier = std::make_unique<OidcVerifier>(*oidc, fetcher, runtime.clock());
        readers = std::make_unique<OidcAuthorizer>(*verifier);
        server.acceptPoolReaders(*readers);
    }
    const CertificateAuthorizer certificates(runtime.store(), suffix);
    HubServer agents(runtime.service(), runtime.reports(), certificates, &counts);
    if (metrics)
        agents.serveMetrics();
    if (!start(server, where, {}) || (mtls && !start(agents, *mtls, " for client certificates")))
        return 1;
    if (oidc && verifier)
        startOidc(*verifier, *oidc);
    if (mtls && runtime.store().policy().isEmpty())
        QTextStream(stderr) << "allot: no policy yet, so no certificate may do anything: "
                               "allot hub policy import FILE"
                            << Qt::endl;
    return QCoreApplication::exec();
}

// `allot hub policy import FILE | check FILE | show`: what callers with a
// client certificate may do. A running hub uses a new one from the next request.
int policyCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    const QString action = args.value(0);
    if (action == "show") {
        const QString text = runtime.store().policy();
        json ? printJson({{"policy", text}}) : void(out() << text << Qt::flush);
        return 0;
    }
    const QString path = args.value(1);
    if ((action != "import" && action != "check") || path.isEmpty())
        return fail("Usage: allot hub policy import FILE | check FILE | show", json);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail("Can't read " + path, json);
    // One byte past the most a policy may be is enough for the check to refuse it.
    const QByteArray text = file.read(MaxPolicyBytes + 1);
    QString problem;
    const std::optional<HubPolicy> policy = parseHubPolicy(text, &problem);
    if (!policy)
        return fail(path + ": " + problem, json);
    if (action == "import" && !runtime.store().setPolicy(QString::fromUtf8(text)))
        return fail("Can't store the policy", json);
    const auto rules = static_cast<int>(policy->rules.size());
    json ? printJson({{"ok", true}, {"rules", rules}})
         : void(out() << (action == "import" ? "Imported " : "Valid: ") << rules << " rules" << Qt::endl);
    return 0;
}

// `allot hub caps import FILE | check FILE | show`: the tokens each ChatGPT
// account is taken to have, for an estimate of its headroom. A running hub
// uses new ones from the next request.
int capsCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    const QString action = args.value(0);
    if (action == "show") {
        const QString text = runtime.store().tokenCapsText();
        json ? printJson({{"caps", text}}) : void(out() << text << Qt::flush);
        return 0;
    }
    const QString path = args.value(1);
    if ((action != "import" && action != "check") || path.isEmpty())
        return fail("Usage: allot hub caps import FILE | check FILE | show", json);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail("Can't read " + path, json);
    const QByteArray text = file.read(MaxPolicyBytes + 1);
    QString problem;
    const auto caps = parseTokenCaps(text, toQt(Runtime::tokenProvider()), &problem);
    if (!caps)
        return fail(path + ": " + problem, json);
    if (action == "import" && !runtime.store().setTokenCaps(QString::fromUtf8(text)))
        return fail("Can't store the caps", json);
    const auto accounts = static_cast<int>(caps->size());
    json ? printJson({{"ok", true}, {"accounts", accounts}})
         : void(out() << (action == "import" ? "Imported caps for " : "Valid: caps for ") << accounts << " accounts"
                      << Qt::endl);
    return 0;
}

// `allot hub calibrate ACCOUNT`: what a ChatGPT account had used at each limit
// it hit, as suggestions for its caps. It changes nothing.
int calibrateCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    const QString account = args.value(0);
    if (account.isEmpty() || args.size() > 1)
        return fail("Usage: allot hub calibrate ACCOUNT", json);
    const QString provider = toQt(Runtime::tokenProvider());
    const std::optional<std::vector<LimitUse>> uses = runtime.service().calibrate(toStd(account));
    if (!uses)
        return fail("The hub knows no " + provider + " account " + account, json);
    if (json) {
        QJsonArray limits;
        for (const LimitUse &use : *uses)
            limits.append(QJsonObject{{"at", static_cast<qint64>(use.at)},
                                      {"windows", QJsonObject{{"5h", static_cast<qint64>(use.inShort)},
                                                              {"7d", static_cast<qint64>(use.inLong)}}}});
        printJson({{"provider", provider}, {"account", account}, {"limits", limits}});
        return 0;
    }
    if (uses->empty()) {
        out() << "No limit recorded for " << account << ", so there is no cap to suggest." << Qt::endl;
        return 0;
    }
    out() << "Tokens " << account << " had used at each limit it hit, as suggested caps:\n";
    for (const LimitUse &use : *uses)
        out() << "  " << QDateTime::fromMSecsSinceEpoch(use.at).toUTC().toString(Qt::ISODate) << "  5h " << use.inShort
              << "  7d " << use.inLong << "\n";
    out() << "An estimate from this account's past limits: only one of the two windows may have run out,\n"
             "and a limit can be one app's own. Nothing was changed; set caps with allot hub caps import FILE."
          << Qt::endl;
    return 0;
}

// `allot hub backup FILE`: a copy of the database as it is now, made while
// the hub runs.
int backupCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    const QString file = args.value(0);
    if (file.isEmpty() || args.size() > 1)
        return fail("Usage: allot hub backup FILE", json);
    if (const Outcome backedUp = runtime.store().backup(file); !backedUp.ok())
        return fail(toQt(backedUp.error), json);
    json ? printJson({{"ok", true}, {"file", file}}) : void(out() << "Backed up to " << file << Qt::endl);
    return 0;
}

// "weekly 25%  session 40%": a budget's shares as they are set.
QString sharesText(const Budget &budget) {
    QStringList shares;
    shares.reserve(static_cast<qsizetype>(budget.shares.size()));
    for (const auto &[window, percent] : budget.shares)
        shares << toQt(window) + " " + QString::number(percent) + "%";
    return shares.join("  ");
}

// The hub's budgets, as `allot hub budget show` prints them.
int showBudgets(const BudgetStore &store, bool json) {
    Budgets budgets;
    if (const Outcome loaded = store.load(budgets); !loaded.ok())
        return fail(toQt(loaded.error), json);
    if (json) {
        printJson(budgetsJson(budgets));
        return 0;
    }
    for (const auto &[project, budget] : budgets.all())
        out() << toQt(project) << "  " << sharesText(budget) << "\n";
    if (budgets.all().empty())
        out() << "No project budgets.\n";
    if (budgets.defaultBudget().isSet())
        out() << "default (every project without a budget)  " << sharesText(budgets.defaultBudget()) << "\n";
    if (budgets.reserve().isSet())
        out() << "reserve (held back for reserve users)  " << sharesText(budgets.reserve()) << "\n";
    QStringList users;
    users.reserve(static_cast<qsizetype>(budgets.reserveUsers().size()));
    for (const std::string &user : budgets.reserveUsers())
        users << toQt(user);
    if (!users.isEmpty())
        out() << "reserve users  " << users.join(", ") << "\n";
    out() << Qt::flush;
    return 0;
}

// `WINDOW=PERCENT ...` (or WINDOW=off to remove the window's share): the
// windows are any provider's; an empty problem when they all are.
QString parseShares(const QStringList &given, bool (*valid)(double), ShareChanges *changes) {
    std::set<std::string> windows;
    for (const ProviderInfo &provider : Runtime::declarations())
        std::transform(provider.windows.cbegin(), provider.windows.cend(), std::inserter(windows, windows.end()),
                       [](const WindowSpec &w) { return w.id; });
    for (const QString &each : given) {
        const qsizetype equals = each.indexOf('=');
        const std::string window = toStd(each.left(equals));
        const QString value = each.mid(equals + 1);
        if (equals < 0 || windows.count(window) == 0)
            return "Not WINDOW=PERCENT with a window a provider has: " + each;
        if (value == "off" || value == "clear") {
            changes->insert_or_assign(window, -1);
            continue;
        }
        bool number = false;
        const double percent = value.toDouble(&number);
        if (!number || !valid(percent))
            return "Not a percent this takes: " + each;
        changes->insert_or_assign(window, percent);
    }
    return given.isEmpty() ? QStringLiteral("Give at least one WINDOW=PERCENT") : QString();
}

// The change one of `allot hub budget set|clear|default|reserve|reserve-user` asks for.
std::optional<BudgetEdit> budgetChange(BudgetService &service, const QStringList &args, QString *problem) {
    const QString action = args.value(0);
    const QString first = args.value(1);
    const std::string project = toStd(first);
    ShareChanges changes;
    if (action == "set" && !first.isEmpty()) {
        *problem = parseShares(args.mid(2), Budget::validShare, &changes);
        return problem->isEmpty() ? std::optional<BudgetEdit>(service.changeShares(project, changes)) : std::nullopt;
    }
    if (action == "clear" && !first.isEmpty() && args.size() == 2)
        return service.clearBudget(project);
    if ((action == "default" || action == "reserve") && first == "clear" && args.size() == 2)
        return action == "default" ? service.clearDefault() : service.clearReserve();
    if (action == "default" || action == "reserve") {
        *problem = parseShares(args.mid(1), action == "default" ? Budget::validShare : Budget::validReserve, &changes);
        if (!problem->isEmpty())
            return std::nullopt;
        return action == "default" ? service.changeDefault(changes) : service.changeReserve(changes);
    }
    const QString mark = args.value(2);
    if (action == "reserve-user" && !first.isEmpty() && (mark == "on" || mark == "off") && args.size() == 3)
        return service.setReserveUser(project, mark == "on");
    *problem = QStringLiteral("Usage: allot hub budget show | set PROJECT WINDOW=PERCENT|off ... | clear PROJECT"
                              " | default WINDOW=PERCENT|off ... | default clear | reserve WINDOW=PERCENT|off ..."
                              " | reserve clear | reserve-user PROJECT on|off");
    return std::nullopt;
}

// `allot hub budget ...`: the budgets the hub holds the fleet's projects to,
// by their keys. A running hub uses a change from the next request.
int budgetCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    BudgetService service(runtime.budgets());
    if (args.isEmpty() || (args.value(0) == "show" && args.size() == 1))
        return showBudgets(runtime.budgets(), json);
    QString problem;
    const std::optional<BudgetEdit> edit = budgetChange(service, args, &problem);
    if (!edit)
        return fail(problem, json);
    if (!edit->ok())
        return fail(budgetErrorText(edit->error), json);
    return showBudgets(runtime.budgets(), json);
}

int keyCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    const QString action = args.value(0);
    const QString name = args.value(1);
    if (action == "add" && !name.isEmpty()) {
        const QString key = newHubKey();
        if (!runtime.store().addKey(name, hubKeyHash(key), runtime.clock().now()))
            return fail("There is a key named " + name + " already", json);
        json ? printJson({{"ok", true}, {"name", name}, {"key", key}}) : void(out() << key << Qt::endl);
        return 0;
    }
    if (action == "revoke" && !name.isEmpty()) {
        if (!runtime.store().revokeKey(name, runtime.clock().now()))
            return fail("No key named " + name + " is in use", json);
        json ? printJson({{"ok", true}, {"name", name}}) : void(out() << "Revoked " << name << Qt::endl);
        return 0;
    }
    if (action != "list")
        return fail("Usage: allot hub key add NAME | list | revoke NAME", json);
    QJsonArray keys;
    for (const SqliteHub::Key &key : runtime.store().keys()) {
        keys.append(QJsonObject{{"name", key.name},
                                {"created", static_cast<qint64>(key.created)},
                                {"revoked", static_cast<qint64>(key.revoked)}});
        if (!json)
            out() << key.name.leftJustified(20) << when(key.created) << (key.revoked > 0 ? "  revoked" : "") << "\n";
    }
    if (json)
        printJson({{"keys", keys}});
    out() << Qt::flush;
    return 0;
}

int aliasCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    const QString account = args.value(0);
    if (!account.isEmpty() && account != "list") {
        const bool clear = args.contains("--clear");
        const QString name = clear ? QString() : args.value(1);
        if (!clear && name.isEmpty())
            return fail("Usage: allot hub alias ACCOUNT NAME | ACCOUNT --clear | list", json);
        if (!runtime.store().setAccountAlias(toStd(account), toStd(name)))
            return fail("Can't store the alias", json);
    }
    QJsonObject aliases;
    for (const auto &[from, to] : runtime.store().accountAliases()) {
        aliases.insert(toQt(from), toQt(to));
        if (!json)
            out() << toQt(from) << " -> " << toQt(to) << "\n";
    }
    if (json)
        printJson({{"aliases", aliases}});
    out() << Qt::flush;
    return 0;
}

// `allot hub fresh [SECONDS | default]`: how long a pool's newest reading
// counts as fresh enough to route work by.
int freshCommand(HubRuntime &runtime, const QStringList &args, bool json) {
    const QString value = args.value(0);
    if (!value.isEmpty()) {
        bool number = false;
        const qlonglong seconds = value == "default" ? 0 : value.toLongLong(&number);
        if ((value != "default" && !number) || seconds < 0)
            return fail("Usage: allot hub fresh [SECONDS | default]", json);
        if (!runtime.store().setFreshFor(seconds * 1000))
            return fail("Can't store the freshness", json);
    }
    const qint64 seconds = runtime.service().pools().freshFor / 1000;
    json ? printJson({{"freshForSeconds", seconds}}) : void(out() << seconds << " seconds" << Qt::endl);
    return 0;
}

// A pool of more than one window lists each under it, its percent in the
// pool's column, so an untouched window beside a tight one shows too.
void printPoolWindows(const Pool &pool) {
    if (pool.windows.size() < 2)
        return;
    for (const PoolWindow &w : pool.windows)
        out() << "    " << toQt(w.window).leftJustified(18)
              << (w.tokens ? QString::number(*w.tokens) + " tokens"
                                 + (w.estimated ? ", about " + QString::number(w.remaining, 'f', 1) + "% left" : "")
                           : QString::number(w.remaining, 'f', 1) + "% left" + (w.active ? "" : "  idle"))
              << "\n";
}

// What a pool's headroom is of: its limit, its tightest window, or nothing known.
QString headroomSource(const Pool &pool) {
    const auto iso = [](std::int64_t ms) { return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate); };
    if (pool.limited)
        return "limited since " + iso(pool.limitedAt) + " until " + iso(pool.retryAt);
    if (pool.estimated)
        return toQt(pool.tightest) + ", estimated";
    return pool.metered ? toQt(pool.tightest) : QStringLiteral("not reported");
}

int poolsCommand(HubRuntime &runtime, const QStringList & /*args*/, bool json) {
    const HubService::PoolsAnswer answer = runtime.service().pools();
    if (json) {
        printJson(poolsJson(answer));
        return 0;
    }
    for (const Pool &pool : answer.pools) {
        out() << (pool.id == answer.recommended ? "* " : "  ") << (toQt(pool.id) + " ").leftJustified(20)
              << (pool.headroomKnown() ? QString::number(pool.headroom, 'f', 1) + "%" : QStringLiteral("–"))
              << " left (" << headroomSource(pool) << ")" << (pool.fresh ? "" : "  stale") << "\n";
        printPoolWindows(pool);
    }
    if (answer.pools.empty())
        out() << "No pools yet: nothing has pushed a reading that names its account.\n";
    out() << Qt::flush;
    return 0;
}

// The hub's commands on its own database, but for `serve`.
struct HubCommand {
    const char *name;
    int (*run)(HubRuntime &runtime, const QStringList &args, bool json);
};
constexpr std::array HubCommands{
    HubCommand{"key", keyCommand},       HubCommand{"policy", policyCommand},
    HubCommand{"caps", capsCommand},     HubCommand{"calibrate", calibrateCommand},
    HubCommand{"alias", aliasCommand},   HubCommand{"pools", poolsCommand},
    HubCommand{"fresh", freshCommand},   HubCommand{"backup", backupCommand},
    HubCommand{"budget", budgetCommand},
};

constexpr const char *ConnectUsage = "Usage: allot hub connect URL [--ca FILE], with the alk_ key on stdin,"
                                     " or allot hub connect URL --cert FILE --key FILE [--ca FILE]";

int saveConnection(const HubConnection &connection, const QString &url, bool json) {
    QString problem;
    if (!saveHubConnection(connection, &problem))
        return fail(problem, json);
    json ? printJson({{"ok", true}, {"url", url}}) : void(out() << "Pushing to " << url << Qt::endl);
    return 0;
}

// `allot hub connect URL --cert FILE --key FILE [--ca FILE]`: the files' paths
// are kept, never what is in them, and nothing is read from stdin.
int connectWithCertificate(QStringList args, bool json) {
    const QString cert = takeOption(args, "--cert");
    const QString key = takeOption(args, "--key");
    const QString ca = takeOption(args, "--ca");
    if (cert.isEmpty() || key.isEmpty())
        return fail("--cert and --key go together, each with a file", json, 2);
    // Anything else left is a mistyped or repeated option.
    const QString url = args.value(0).trimmed();
    if (args.size() != 1 || url.isEmpty())
        return fail(ConnectUsage, json);
    if (!Plain::safeHubUrl(toStd(url)))
        return fail(toQt(Plain::hubUrlProblem(toStd(url))), json, 2);
    // The daemon runs in another folder.
    const QDir here = QDir::current();
    const HubConnection connection{url.endsWith('/') ? url.chopped(1) : url,
                                   {},
                                   ca.isEmpty() ? QString() : here.absoluteFilePath(ca),
                                   here.absoluteFilePath(cert),
                                   here.absoluteFilePath(key)};
    if (const QString problem = hubCertificateProblem(connection); !problem.isEmpty())
        return fail(problem, json, 2);
    return saveConnection(connection, url, json);
}

// `allot hub connect URL [--ca FILE]`, with the key on stdin (so it isn't in
// the shell's history or the process list), or with a client certificate.
int connect(QStringList args, bool json) {
    if (args.contains("--cert") || args.contains("--key"))
        return connectWithCertificate(std::move(args), json);
    const QString ca = takeOption(args, "--ca");
    const QString url = args.value(0).trimmed();
    if (!url.isEmpty() && !Plain::safeHubUrl(toStd(url)))
        return fail(toQt(Plain::hubUrlProblem(toStd(url))), json, 2);
    const QString key = QTextStream(stdin).readLine().trimmed();
    if (url.isEmpty() || !key.startsWith("alk_"))
        return fail(ConnectUsage, json);
    return saveConnection({url.endsWith('/') ? url.chopped(1) : url, key, ca}, url, json);
}

// `allot hub push`: pushes every provider's new rows now (the daemon does it
// on every tick).
int push(bool json) {
    QJsonArray reports;
    bool failed = false;
    const QStringList ids = Runtime::usageIds();
    for (const QString &id : ids) {
        Runtime runtime(id);
        if (!runtime.open())
            return fail(runtime.error(), json);
        // What the transcripts gained since the daemon last looked goes too.
        if (runtime.tokenOnly()) {
            const auto scan = runtime.scanTokens();
            if (scan.failed || scan.unread > 0)
                return fail("Could not scan the usage ledger", json);
        } else {
            runtime.sync().scan();
        }
        QString problem;
        const std::optional<PushService::Report> report = runtime.pushToHub(&problem);
        if (!report)
            return fail(problem.isEmpty() ? "No hub: connect one with allot hub connect URL" : problem, json);
        failed = failed || !report->error.empty();
        reports.append(QJsonObject{{"provider", id},
                                   {"messages", report->messages},
                                   {"readings", report->readings},
                                   {"error", toQt(report->error)}});
        if (!json)
            out() << id << ": " << report->messages << " messages, " << report->readings << " readings"
                  << (report->error.empty() ? "" : " (stopped: " + toQt(report->error) + ")") << Qt::endl;
    }
    if (json)
        printJson({{"ok", !failed}, {"pushed", reports}});
    return failed ? 1 : 0;
}

// `allot hub status`: whether this machine is connected to a hub, and which;
// never its key.
int hubStatus(bool json) {
    QString problem;
    const std::optional<HubConnection> connection = loadHubConnection(&problem);
    if (!problem.isEmpty())
        return fail(problem, json);
    if (json) {
        QJsonObject o{{"configured", connection.has_value()}};
        if (connection)
            o.insert("url", connection->url);
        printJson(o);
        return 0;
    }
    out() << (connection ? "Connected to " + connection->url
                         : QStringLiteral("No hub: connect one with allot hub connect URL"))
          << Qt::endl;
    return 0;
}
}  // namespace

namespace Cli {
int hub(const QStringList &arguments) {
    QStringList args = arguments;
    const bool json = args.removeAll("--json") > 0;
    // This machine's side: the hub it pushes to.
    if (args.value(0) == "connect")
        return connect(args.mid(1), json);
    if (args.value(0) == "disconnect")
        return forgetHubConnection() ? 0 : fail("Can't remove the hub connection", json);
    if (args.value(0) == "push")
        return push(json);
    if (args.value(0) == "status")
        return hubStatus(json);
    const QString db = takeOption(args, "--db");
    // Opening the hub would make an empty database where none is: a backup of that is no backup, and calibrating writes
    // nothing.
    if ((args.value(0) == "backup" || args.value(0) == "calibrate")
        && !QFileInfo::exists(db.isEmpty() ? Paths::hubDatabase() : db))
        return fail("There is no hub database at " + (db.isEmpty() ? Paths::hubDatabase() : db), json);
    HubRuntime runtime(db);
    if (!runtime.ok())
        return fail(runtime.error(), json);
    const QString action = args.value(0);
    if (action == "serve")
        return serve(runtime, args.mid(1));
    const auto *const command = std::find_if(HubCommands.begin(), HubCommands.end(),
                                             [&action](HubCommand each) { return action == each.name; });
    if (command != HubCommands.end())
        return command->run(runtime, args.mid(1), json);
    return fail("Usage: allot hub connect URL [--cert FILE --key FILE] [--ca FILE] | disconnect | push | status"
                " | serve [--listen HOST:PORT] [--tls-cert FILE --tls-key FILE] [--no-metrics]"
                " [--oidc-issuer URL --oidc-audience AUD ... [--oidc-ca-cert FILE] [--oidc-jwks-url URL]"
                " [--oidc-jwks-cache FILE]]"
                " [--mtls-listen HOST:PORT --mtls-cert FILE --mtls-key FILE --mtls-client-ca FILE"
                " --mtls-san-suffix DOMAIN] | key add|list|revoke | policy import|check|show"
                " | caps import|check|show | calibrate ACCOUNT | alias ACCOUNT NAME | fresh [SECONDS]"
                " | pools [--json] | backup FILE"
                " | budget show|set|clear|default|reserve|reserve-user   (each takes --db PATH)",
                json);
}
}  // namespace Cli
