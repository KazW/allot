#include "infra/http/hubserver.h"

#include "app/fleetreports.h"
#include "app/hubservice.h"
#include "infra/http/hubjson.h"
#include "infra/http/hubauth.h"
#include "infra/http/hubmetrics.h"
#include "qtstd.h"

#include <QFile>
#include <QHttpHeaders>
#include <QHttpServerRequest>
#include <QHttpServerResponder>
#include <QHttpServerResponse>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpServer>
#include <QUrlQuery>
#include <algorithm>
#include <chrono>
#include <iterator>
#include <memory>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <utility>
#include <vector>

namespace {
using Status = QHttpServerResponse::StatusCode;

QHttpServerResponse failure(const QString &message, Status status) {
    return {QJsonObject{{"ok", false}, {"error", message}}, status};
}

// Whether the private key in PEM is the certificate's own. Qt takes a key and
// a certificate that don't belong together, and every handshake then fails: a
// certificate renewed before its key is written is that, for a moment.
bool keyFits(const QSslCertificate &certificate, const QByteArray &keyPem) {
    using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;
    const QByteArray certificatePem = certificate.toPem();
    const Bio certificateBio(BIO_new_mem_buf(certificatePem.constData(), static_cast<int>(certificatePem.size())),
                             &BIO_free);
    const Bio keyBio(BIO_new_mem_buf(keyPem.constData(), static_cast<int>(keyPem.size())), &BIO_free);
    if (!certificateBio || !keyBio)
        return false;
    // No passphrase: a key that needs one isn't asked for one on the terminal.
    pem_password_cb *const none = [](char * /*buffer*/, int /*size*/, int /*writing*/, void * /*data*/) { return 0; };
    const std::unique_ptr<X509, decltype(&X509_free)> x509(
        PEM_read_bio_X509(certificateBio.get(), nullptr, none, nullptr), &X509_free);
    const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        PEM_read_bio_PrivateKey(keyBio.get(), nullptr, none, nullptr), &EVP_PKEY_free);
    return x509 && key && X509_check_private_key(x509.get(), key.get()) == 1;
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
    if (!keyFits(chain.first(), pem)) {
        *error = QStringLiteral("The key %1 isn't the certificate %2's").arg(where.keyFile, where.certFile);
        return false;
    }
    *tls = QSslConfiguration::defaultConfiguration();
    tls->setLocalCertificateChain(chain);
    tls->setPrivateKey(key);
    tls->setPeerVerifyMode(QSslSocket::VerifyNone);
    if (where.clientCaFile.isEmpty())
        return true;
    const QList<QSslCertificate> authorities = QSslCertificate::fromPath(where.clientCaFile, QSsl::Pem);
    if (authorities.isEmpty()) {
        *error = QStringLiteral("Can't read the client authorities %1").arg(where.clientCaFile);
        return false;
    }
    // These alone, not the system's.
    tls->setCaCertificates(authorities);
    tls->setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls->setProtocol(QSsl::TlsV1_3OrLater);
    return true;
}
}  // namespace

void HubServer::route() {
    m_server.route("/v1/health", QHttpServerRequest::Method::Get, [this] { return health(); });
    m_server.route("/v1/ingest", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &request) { return ingest(request); });
    m_server.route("/v1/pools", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &request) { return pools(request); });
    m_server.route("/v1/status", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &request) { return status(request); });
    m_server.route("/v1/budget", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest &request) { return budget(request); });
    m_server.route("/v1/select", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest &request) { return select(request); });
    m_server.setMissingHandler(&m_server, [this](const QHttpServerRequest &request, QHttpServerResponder &responder) {
        if (m_metrics)
            m_metrics->answered(request.url().path(), static_cast<int>(Status::NotFound));
        responder.sendResponse(failure(QStringLiteral("No such route"), Status::NotFound));
    });
    if (m_metrics)
        m_server.addAfterRequestHandler(
            &m_server, [this](const QHttpServerRequest &request, QHttpServerResponse &response) {
                m_metrics->answered(request.url().path(), static_cast<int>(response.statusCode()));
            });
}

void HubServer::serveMetrics() {
    if (!m_metrics)
        return;
    m_server.route("/metrics", QHttpServerRequest::Method::Get, [this](const QHttpServerRequest &request) {
        // Each pool's series only for a caller who may read /v1/pools, decided as it is there.
        const bool readable = !refusal(request, {HubAction::Read});
        return QHttpServerResponse(HubMetrics::ContentType, m_metrics->text(m_hub.pools(), m_hub.healthy(), readable));
    });
}

QHttpServerResponse HubServer::health() const {
    if (!m_hub.healthy())
        return failure(QStringLiteral("The hub's database doesn't answer"), Status::ServiceUnavailable);
    return {QJsonObject{{"ok", true}}};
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
        m_tls = ssl;
        tcp = ssl;
    }
    if (!tcp->listen(where.address, where.port) || !m_server.bind(tcp)) {
        *error = QStringLiteral("Can't listen on %1:%2: %3")
                     .arg(where.address.toString())
                     .arg(where.port)
                     .arg(tcp->errorString());
        delete tcp;
        m_tls = nullptr;
        return false;
    }
    m_where = where;
    if (m_tls) {
        QObject::connect(&m_reload, &QTimer::timeout, &m_server, [this] { reloadCertificates(); });
        m_reload.start(std::chrono::minutes(1));
    }
    return true;
}

bool HubServer::reloadCertificates() {
    QSslConfiguration tls;
    QString problem;
    if (!m_tls || !loadTls(m_where, &tls, &problem))
        return false;
    m_tls->setSslConfiguration(tls);
    return true;
}

quint16 HubServer::port() const {
    const QList<QTcpServer *> servers = m_server.servers();
    return servers.isEmpty() ? 0 : servers.first()->serverPort();
}

std::optional<QHttpServerResponse> HubServer::refusal(const QHttpServerRequest &request,
                                                      const std::vector<HubAction> &actions, HubCaller *caller) const {
    const HubCaller found = m_auth.access(request, actions);
    if (caller)
        *caller = found;
    switch (found.verdict) {
    case HubCaller::Verdict::Allowed:
        return std::nullopt;
    case HubCaller::Verdict::Forbidden:
        if (found.refused == std::vector<HubAction>{HubAction::PushReadings})
            return failure(QStringLiteral("The hub's policy doesn't let %1 push plan readings").arg(found.principal),
                           Status::Forbidden);
        return failure(QStringLiteral("The hub's policy doesn't let %1 do this").arg(found.principal),
                       Status::Forbidden);
    case HubCaller::Verdict::Unknown:
        break;
    }
    return failure(m_auth.needed(), Status::Unauthorized);
}

QHttpServerResponse HubServer::ingest(const QHttpServerRequest &request) {
    HubCaller caller;
    if (std::optional<QHttpServerResponse> refused = refusal(request, {HubAction::Push}, &caller))
        return std::move(*refused);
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
    // A certificate names its machine, so a push made with one may leave it
    // out; one made with a key has nothing else to go by.
    if (batch.machine.empty() && caller.machine.isEmpty())
        return failure("A push names its machine", Status::BadRequest);
    if (batch.machine.empty())
        batch.machine = toStd(caller.machine);
    else if (!caller.machine.isEmpty() && toStd(caller.machine) != batch.machine)
        return failure(QStringLiteral("%1 pushes as the machine %1, not %2").arg(caller.machine, toQt(batch.machine)),
                       Status::Forbidden);
    // The plan's readings set every pool's headroom, so a caller may push
    // usage without being trusted with them: a batch that carries any is
    // refused whole, and nothing of it is kept. Both are decided again
    // together, on one reading of the policy: the one above may have been
    // replaced since. A limit needs no more than usage does: the agent that was
    // refused reports it, and it only counts for a plan without readings.
    if (!batch.readings.empty()) {
        if (std::optional<QHttpServerResponse> refused =
                refusal(request, {HubAction::Push, HubAction::PushReadings}, &caller))
            return std::move(*refused);
    }
    bool stored = false;
    const IngestCount count = m_hub.ingest(batch, &stored);
    if (!stored)
        return failure("The hub couldn't store the push; send it again", Status::ServiceUnavailable);
    if (m_metrics)
        m_metrics->ingested(count);
    QJsonObject answer = countJson(count);
    answer.insert("ok", true);
    return {answer};
}

QHttpServerResponse HubServer::pools(const QHttpServerRequest &request) const {
    HubCaller caller;
    std::optional<QHttpServerResponse> refused = refusal(request, {HubAction::Read}, &caller);
    if (refused && caller.verdict == HubCaller::Verdict::Unknown && m_poolReaders) {
        const HubCaller reader = m_poolReaders->access(request, {HubAction::Read});
        if (reader.verdict != HubCaller::Verdict::Allowed && reader.retryable) {
            QHttpServerResponse busy = failure(reader.reason, Status::ServiceUnavailable);
            QHttpHeaders headers = busy.headers();
            headers.append(QHttpHeaders::WellKnownHeader::RetryAfter, "1");
            busy.setHeaders(std::move(headers));
            return busy;
        }
        if (reader.verdict != HubCaller::Verdict::Allowed)
            return failure(reader.reason.isEmpty() ? m_poolReaders->needed()
                                                   : m_poolReaders->needed() + " (" + reader.reason + ")",
                           Status::Unauthorized);
        refused.reset();
    }
    if (refused)
        return std::move(*refused);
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

// The answer when there is no report or decision.
QHttpServerResponse problemResponse(const FleetReports::Answer &answer, const QString &provider) {
    if (answer.problem == FleetReports::Problem::NoBudgets)
        return failure(QStringLiteral("The hub can't read its budgets"), Status::ServiceUnavailable);
    return failure(problemText(answer, provider), Status::NotFound);
}
}  // namespace

QHttpServerResponse HubServer::status(const QHttpServerRequest &request) const {
    if (std::optional<QHttpServerResponse> refused = refusal(request, {HubAction::Read}))
        return std::move(*refused);
    const QUrlQuery query = request.query();
    const QString provider = query.queryItemValue("provider", QUrl::FullyDecoded);
    const QString account = query.queryItemValue("account", QUrl::FullyDecoded);
    if (provider.isEmpty() || account.isEmpty())
        return failure("Name the plan: /v1/status?provider=P&account=A (see /v1/pools)", Status::BadRequest);
    const FleetReports::Answer answer = m_reports.status(toStd(provider), toStd(account));
    if (!answer.report)
        return problemResponse(answer, provider);
    return {statusJson(answer)};
}

QHttpServerResponse HubServer::budget(const QHttpServerRequest &request) const {
    if (std::optional<QHttpServerResponse> refused = refusal(request, {HubAction::Read}))
        return std::move(*refused);
    const QUrlQuery query = request.query();
    const auto item = [&query](const char *name) { return query.queryItemValue(name, QUrl::FullyDecoded); };
    FleetReports::BudgetQuestion question;
    question.provider = toStd(item("provider"));
    question.account = toStd(item("account"));
    question.project = toStd(item("project"));
    question.group = toStd(item("group"));
    if (question.provider.empty() || question.account.empty())
        return failure("Name the plan: /v1/budget?provider=P&account=A[&project=X][&priority=normal]",
                       Status::BadRequest);
    const QString priority = query.hasQueryItem("priority") ? item("priority") : QStringLiteral("normal");
    const std::optional<Priority> wanted = priorityNamed(toStd(priority));
    if (!wanted)
        return failure("priority is one of low, normal, high, critical", Status::BadRequest);
    question.priority = *wanted;
    const FleetReports::BudgetAnswer answer = m_reports.budget(question);
    if (answer.problem != FleetReports::Problem::None) {
        FleetReports::Answer missing;
        missing.problem = answer.problem;
        missing.known = answer.known;
        return problemResponse(missing, toQt(question.provider));
    }
    return {budgetJson(answer)};
}

QHttpServerResponse HubServer::select(const QHttpServerRequest &request) const {
    if (std::optional<QHttpServerResponse> refused = refusal(request, {HubAction::Read}))
        return std::move(*refused);
    const QByteArray body = request.body();
    if (body.size() > MaxSelectBody)
        return failure(QStringLiteral("A selection is at most %1 bytes").arg(MaxSelectBody), Status::PayloadTooLarge);
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
        return failure("The body isn't a JSON object", Status::BadRequest);
    FleetReports::SelectQuestion question;
    QString problem;
    if (!readSelect(doc.object(), &question, &problem))
        return failure(problem, Status::BadRequest);
    const FleetReports::SelectAnswer answer = m_reports.select(question);
    if (answer.problem != FleetReports::Problem::None)
        return failure(QStringLiteral("The hub can't read its budgets"), Status::ServiceUnavailable);
    return {selectJson(question, answer)};
}
