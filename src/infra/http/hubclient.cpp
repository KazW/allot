#include "infra/http/hubclient.h"

#include "infra/http/hubjson.h"
#include "infra/paths.h"
#include "qtstd.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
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

Outcome HttpHubClient::send(const IngestBatch &batch) {
    QNetworkRequest request(QUrl(m_connection.url + "/v1/ingest"));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("Authorization", "Bearer " + m_connection.key.toLatin1());
    request.setTransferTimeout(m_timeoutMs);
    if (!m_connection.ca.isEmpty()) {
        QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
        tls.addCaCertificates(QSslCertificate::fromPath(m_connection.ca, QSsl::Pem));
        request.setSslConfiguration(tls);
    }
    QNetworkAccessManager network;
    QNetworkReply *reply = network.post(request, QJsonDocument(batchJson(batch)).toJson(QJsonDocument::Compact));
    QEventLoop wait;
    QObject::connect(reply, &QNetworkReply::finished, &wait, &QEventLoop::quit);
    wait.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QJsonObject answer = QJsonDocument::fromJson(reply->readAll()).object();
    const QString networkError = reply->errorString();
    const bool failedToConnect = reply->error() != QNetworkReply::NoError && status == 0;
    reply->deleteLater();
    if (failedToConnect)
        return Outcome::failure(
            toStd(QStringLiteral("Can't reach the hub at %1: %2").arg(m_connection.url, networkError)));
    if (status != 200 || !answer.value("ok").toBool())
        return Outcome::failure(toStd(QStringLiteral("The hub refused the push (HTTP %1): %2")
                                          .arg(status)
                                          .arg(answer.value("error").toString(networkError))));
    return {};
}
