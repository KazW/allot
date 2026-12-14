#include "cli/hub.h"

#include "hubruntime.h"
#include "infra/http/hubauth.h"
#include "infra/http/hubjson.h"
#include "infra/http/hubkeys.h"
#include "infra/http/hubserver.h"
#include "qtstd.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

namespace {
QTextStream &out() {
    static QTextStream s(stdout);
    return s;
}

int fail(const QString &message, bool json) {
    if (json)
        out() << QJsonDocument(QJsonObject{{"ok", false}, {"error", message}}).toJson(QJsonDocument::Compact)
              << Qt::endl;
    QTextStream(stderr) << "allot: " << message << Qt::endl;
    return 1;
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

int serve(HubRuntime &runtime, QStringList args) {
    HubListen where;
    if (!parseListen(takeOption(args, "--listen"), &where))
        return fail("--listen takes HOST:PORT, e.g. 0.0.0.0:17300", false);
    where.certFile = takeOption(args, "--tls-cert");
    where.keyFile = takeOption(args, "--tls-key");
    if (where.certFile.isEmpty() != where.keyFile.isEmpty())
        return fail("--tls-cert and --tls-key go together", false);
    const KeyAuthorizer keys(runtime.store());
    HubServer server(runtime.service(), keys);
    QString problem;
    if (!server.listen(where, &problem))
        return fail(problem, false);
    out() << "allot hub: listening on " << (where.certFile.isEmpty() ? "http" : "https") << "://"
          << where.address.toString() << ":" << server.port() << Qt::endl;
    return QCoreApplication::exec();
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

int poolsCommand(HubRuntime &runtime, bool json) {
    const HubService::PoolsAnswer answer = runtime.service().pools();
    if (json) {
        printJson(poolsJson(answer));
        return 0;
    }
    for (const Pool &pool : answer.pools)
        out() << (pool.id == answer.recommended ? "* " : "  ") << toQt(pool.id).leftJustified(20)
              << QString::number(pool.headroom, 'f', 1) << "% left (" << toQt(pool.tightest) << ")"
              << (pool.fresh ? "" : "  stale") << "\n";
    if (answer.pools.empty())
        out() << "No pools yet: nothing has pushed a reading that names its account.\n";
    out() << Qt::flush;
    return 0;
}
}  // namespace

namespace Cli {
int hub(const QStringList &arguments) {
    QStringList args = arguments;
    const bool json = args.removeAll("--json") > 0;
    HubRuntime runtime(takeOption(args, "--db"));
    if (!runtime.ok())
        return fail(runtime.error(), json);
    const QString action = args.value(0);
    if (action == "serve")
        return serve(runtime, args.mid(1));
    if (action == "key")
        return keyCommand(runtime, args.mid(1), json);
    if (action == "alias")
        return aliasCommand(runtime, args.mid(1), json);
    if (action == "pools")
        return poolsCommand(runtime, json);
    if (action == "fresh")
        return freshCommand(runtime, args.mid(1), json);
    return fail("Usage: allot hub serve [--listen HOST:PORT] [--tls-cert FILE --tls-key FILE] | key add|list|revoke"
                " | alias ACCOUNT NAME | fresh [SECONDS] | pools [--json]   (each takes --db PATH)",
                json);
}
}  // namespace Cli
