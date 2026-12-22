#include "infra/http/hubclient.h"

#include "infra/paths.h"
#include "infra/plain/huburl.h"
#include "infra/plain/hubwire.h"
#include "qtstd.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTimer>
#include <QUrl>
#include <cstdio>
#include <mutex>
#include <string>

std::optional<HubConnection> loadHubConnection(QString *error) {
    const QString path = Paths::hubConnection();
    QFile file(path);
    if (!file.exists())
        return std::nullopt;
    const QFile::Permissions open = QFile::ReadGroup | QFile::ReadOther | QFile::WriteGroup | QFile::WriteOther;
    if ((file.permissions() & open) != 0) {
        *error = QStringLiteral("%1 holds a key, so only you may read it: chmod 600 %1").arg(path);
        return std::nullopt;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Can't read %1").arg(path);
        return std::nullopt;
    }
    const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    HubConnection connection{json.value("url").toString(), json.value("key").toString(), json.value("ca").toString()};
    if (!QUrl(connection.url).isValid() || connection.url.isEmpty() || !connection.key.startsWith("alk_")) {
        *error = QStringLiteral("%1 needs a \"url\" and an alk_ \"key\"").arg(path);
        return std::nullopt;
    }
    if (QUrl(connection.url).scheme() == "http" && !Plain::safeHubUrl(toStd(connection.url))) {
        static std::once_flag warning;
        std::call_once(warning, [] {
            static_cast<void>(std::fputs("allot: the hub connection sends its key unencrypted; reconnect with https:// "
                                         "(plain http to other hosts stops working in a later release)\n",
                                         stderr));
        });
    }
    return connection;
}

bool saveHubConnection(const HubConnection &connection, QString *error) {
    const QString path = Paths::hubConnection();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    QJsonObject json{{"url", connection.url}, {"key", connection.key}};
    if (!connection.ca.isEmpty())
        json.insert("ca", connection.ca);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)
        || file.write(QJsonDocument(json).toJson()) < 0 || !file.commit()) {
        *error = QStringLiteral("Can't write %1").arg(path);
        return false;
    }
    return true;
}

bool forgetHubConnection() {
    const QString path = Paths::hubConnection();
    return !QFile::exists(path) || QFile::remove(path);
}

QString hubConnectionId(const HubConnection &connection) {
    const QByteArray text = (connection.url + '\n' + connection.key).toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex().first(16));
}

namespace {
QNetworkRequest hubRequest(const HubConnection &connection, const QString &pathAndQuery, int timeoutMs) {
    QNetworkRequest request(QUrl(connection.url + pathAndQuery));
    request.setRawHeader("Authorization", "Bearer " + connection.key.toLatin1());
    request.setTransferTimeout(timeoutMs);
    if (!connection.ca.isEmpty()) {
        QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
        tls.addCaCertificates(QSslCertificate::fromPath(connection.ca, QSsl::Pem));
        request.setSslConfiguration(tls);
    }
    return request;
}

void waitFor(const QNetworkReply *reply) {
    QEventLoop wait;
    QObject::connect(reply, &QNetworkReply::finished, &wait, &QEventLoop::quit);
    wait.exec();
}
}  // namespace

Outcome HttpHubClient::send(const IngestBatch &batch) {
    QNetworkRequest request = hubRequest(m_connection, "/v1/ingest", m_timeoutMs);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    QNetworkAccessManager network;
    QNetworkReply *reply = network.post(request, QByteArray::fromStdString(Plain::pushText(batch)));
    waitFor(reply);
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const std::string answer = reply->readAll().toStdString();
    const QString networkError = reply->errorString();
    const bool failedToConnect = reply->error() != QNetworkReply::NoError && status == 0;
    reply->deleteLater();
    if (failedToConnect)
        return Outcome::failure(
            toStd(QStringLiteral("Can't reach the hub at %1: %2").arg(m_connection.url, networkError)));
    return Plain::pushOutcome(status, answer, !batch.limits.empty());
}

FleetFetch HttpFleetSource::get(const QString &pathAndQuery) {
    QNetworkAccessManager network;
    QNetworkReply *reply = network.get(hubRequest(m_connection, pathAndQuery, m_timeoutMs));
    // The request's own timeout counts only silence: a hub that trickles its answer would never meet it.
    bool late = false;
    QTimer::singleShot(m_timeoutMs, reply, [reply, &late] {
        late = true;
        reply->abort();
    });
    waitFor(reply);
    const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString networkError = late ? QStringLiteral("it took too long to answer") : reply->errorString();
    // Below the content errors (an HTTP status) are the connection's own: the answer was cut off.
    const bool cutOff = reply->error() != QNetworkReply::NoError && reply->error() < QNetworkReply::ContentAccessDenied;
    reply->deleteLater();
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (code == 200 && !cutOff && doc.isObject())
        return {FleetFetch::Kind::Ok, body.toStdString(), {}, {}};
    // A 4xx is the hub refusing, even when the rest of its answer never came.
    const bool refused = code >= 400 && code < 500;
    if (code == 0 || (cutOff && !refused))
        return {FleetFetch::Kind::Unreachable,
                {},
                {},
                toStd(QStringLiteral("Can't reach the hub at %1: %2").arg(m_connection.url, networkError))};
    const QString said = doc.object().value("error").toString();
    const QString why = QStringLiteral("The hub answered %1%2").arg(code).arg(said.isEmpty() ? "" : ": " + said);
    // A 5xx (or a 200 that isn't JSON) is the hub failing, not refusing.
    return {refused ? FleetFetch::Kind::Refused : FleetFetch::Kind::Unreachable, {}, {}, toStd(why)};
}

FleetFetch HttpFleetSource::pools() {
    FleetFetch fetched = get("/v1/pools");
    if (fetched.kind == FleetFetch::Kind::Ok)
        fetched.pools = fleetPoolRefs(QByteArray::fromStdString(fetched.payload));
    return fetched;
}

FleetFetch HttpFleetSource::status(const std::string &provider, const std::string &account) {
    const auto encoded = [](const std::string &text) {
        return QString::fromLatin1(QUrl::toPercentEncoding(toQt(text)));
    };
    return get("/v1/status?provider=" + encoded(provider) + "&account=" + encoded(account));
}

std::vector<FleetPoolRef> fleetPoolRefs(const QByteArray &payload) {
    std::vector<FleetPoolRef> refs;
    const QJsonArray pools = QJsonDocument::fromJson(payload).object().value("pools").toArray();
    for (const auto &pool : pools) {
        const QJsonObject o = pool.toObject();
        refs.push_back({toStd(o.value("id").toString()), toStd(o.value("provider").toString()),
                        toStd(o.value("account").toString())});
    }
    return refs;
}
