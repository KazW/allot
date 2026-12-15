#include "infra/http/hubserver.h"

#include "app/fleetreports.h"
#include "app/hubservice.h"
#include "infra/http/hubjson.h"
#include "infra/http/hubauth.h"
#include "qtstd.h"

#include <QFile>
#include <QHttpServerRequest>
#include <QHttpServerResponse>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QTcpServer>
#include <QUrlQuery>
#include <algorithm>
#include <iterator>

namespace {
using Status = QHttpServerResponse::StatusCode;

QHttpServerResponse failure(const QString &message, Status status) {
    return {QJsonObject{{"ok", false}, {"error", message}}, status};
}

// The key and certificate in two PEM files; false, with the reason, when not.
bool loadTls(const HubListen &where, QSslConfiguration *tls, QString *error) {
    const QList<QSslCertificate> chain = QSslCertificate::fromPath(where.certFile, QSsl::Pem);
    QFile keyFile(where.keyFile);
    if (chain.isEmpty() || !keyFile.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Can't read the certificate %1 or the key %2").arg(where.certFile, where.keyFile);
        return false;
    }
    const QByteArray pem = keyFile.readAll();
    QSslKey key(pem, QSsl::Ec);
    if (key.isNull())
        key = QSslKey(pem, QSsl::Rsa);
    if (key.isNull()) {
        *error = QStringLiteral("%1 isn't an EC or RSA private key in PEM").arg(where.keyFile);
        return false;
    }
    *tls = QSslConfiguration::defaultConfiguration();
    tls->setLocalCertificateChain(chain);
    tls->setPrivateKey(key);
    return true;
}
}  // namespace

void HubServer::route() {
    m_server.route("/v1/health", QHttpServerRequest::Method::Get,
                   [] { return QHttpServerResponse(QJsonObject{{"ok", true}}); });
    m_server.route("/v1/ingest", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &request) { return ingest(request); });
    m_server.route("/v1/pools", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &request) { return pools(request); });
    m_server.route("/v1/status", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &request) { return status(request); });
}

bool HubServer::listen(const HubListen &where, QString *error) {
    QTcpServer *tcp = nullptr;
    if (where.certFile.isEmpty()) {
        tcp = new QTcpServer(&m_server);
    } else {
        QSslConfiguration tls;
        if (!loadTls(where, &tls, error))
            return false;
        auto *ssl = new QSslServer(&m_server);
        ssl->setSslConfiguration(tls);
        tcp = ssl;
    }
    if (!tcp->listen(where.address, where.port) || !m_server.bind(tcp)) {
        *error = QStringLiteral("Can't listen on %1:%2: %3")
                     .arg(where.address.toString())
                     .arg(where.port)
                     .arg(tcp->errorString());
        delete tcp;
        return false;
    }
    return true;
}

quint16 HubServer::port() const {
    const QList<QTcpServer *> servers = m_server.servers();
    return servers.isEmpty() ? 0 : servers.first()->serverPort();
}

bool HubServer::authorized(const QHttpServerRequest &request) const { return m_auth.principal(request).has_value(); }

QHttpServerResponse HubServer::ingest(const QHttpServerRequest &request) {
    if (!authorized(request))
        return failure("A valid key is needed: Authorization: Bearer alk_…", Status::Unauthorized);
    const QByteArray body = request.body();
    if (body.size() > MaxBody)
        return failure(QStringLiteral("A push is at most %1 bytes").arg(MaxBody), Status::PayloadTooLarge);
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
        return failure("The body isn't a JSON object", Status::BadRequest);
    IngestBatch batch;
    QString problem;
    if (!readBatch(doc.object(), &batch, &problem))
        return failure(problem, Status::BadRequest);
    if (batch.machine.empty())
        return failure("A push names its machine", Status::BadRequest);
    bool stored = false;
    const IngestCount count = m_hub.ingest(batch, &stored);
    if (!stored)
        return failure("The hub couldn't store the push; send it again", Status::ServiceUnavailable);
    QJsonObject answer = countJson(count);
    answer.insert("ok", true);
    return {answer};
}

QHttpServerResponse HubServer::pools(const QHttpServerRequest &request) const {
    if (!authorized(request))
        return failure("A valid key is needed: Authorization: Bearer alk_…", Status::Unauthorized);
    return {poolsJson(m_hub.pools())};
}

namespace {
// Why there is no report, and what could be asked for instead.
QString problemText(const FleetReports::Answer &answer, const QString &provider) {
    QStringList known;
    known.reserve(static_cast<qsizetype>(answer.known.size()));
    std::transform(answer.known.cbegin(), answer.known.cend(), std::back_inserter(known),
                   [](const std::string &name) { return toQt(name); });
    const QString there = known.isEmpty() ? QStringLiteral("none") : known.join(", ");
    return answer.problem == FleetReports::Problem::NoSuchProvider
               ? QString("No such provider; there are: %1").arg(there)
               : QString("No such account of %1; there are: %2").arg(provider, there);
}
}  // namespace

QHttpServerResponse HubServer::status(const QHttpServerRequest &request) const {
    if (!authorized(request))
        return failure("A valid key is needed: Authorization: Bearer alk_…", Status::Unauthorized);
    const QUrlQuery query = request.query();
    const QString provider = query.queryItemValue("provider", QUrl::FullyDecoded);
    const QString account = query.queryItemValue("account", QUrl::FullyDecoded);
    if (provider.isEmpty() || account.isEmpty())
        return failure("Name the plan: /v1/status?provider=P&account=A (see /v1/pools)", Status::BadRequest);
    const FleetReports::Answer answer = m_reports.status(toStd(provider), toStd(account));
    if (!answer.report)
        return failure(problemText(answer, provider), Status::NotFound);
    return {statusJson(answer)};
}
