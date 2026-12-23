#pragma once

#include "domain/hub_policy.h"
#include "infra/http/hubauth.h"

#include <QHostAddress>
#include <QHttpServer>
#include <QString>
#include <QTimer>
#include <optional>
#include <vector>

class FleetReports;
class HubMetrics;
class HubService;
class QSslServer;

// Where the hub listens: what it needs to start, and nothing else (its keys,
// account names and everything that can change while it runs are in its
// database). Without a certificate it speaks plain HTTP, for a proxy in front
// of it to terminate TLS.
struct HubListen {
    QHostAddress address = QHostAddress::LocalHost;
    quint16 port = 17300;
    QString certFile;
    QString keyFile;
    // The authorities whose client certificates are let in. With this nobody
    // connects without one, and only over TLS 1.3.
    QString clientCaFile;
};

// The hub's HTTP API:
//   GET  /v1/health  {"ok": true}, with no key; 503 when the database doesn't answer
//   POST /v1/ingest  a machine's push (see hubjson.h); answers what was taken
//   GET  /v1/pools   each pool's headroom and pace, and the one to route work to;
//                    on a listener told to, an OIDC token may read it too
//   GET  /v1/status?provider=P&account=A  the account's report over every machine
//   GET  /v1/budget?provider=P&account=A[&project=X][&priority=low|normal|high|critical][&group=G]
//                    whether a dispatcher may start work of that priority there
//                    (see budgetJson)
//   POST /v1/select  which of several accounts to start work on (see readSelect
//                    and selectJson); these three answer 503 when the budgets
//                    can't be read
//   GET  /metrics    HubMetrics' counts, once serveMetrics() asks for it: only the
//                    totals, and each pool's series too for a caller whose key,
//                    or certificate under the policy, may read /v1/pools
// Every call but health and metrics needs what its authorizer asks for. One
// server is one listener: the hub runs one for keys and, in a cluster, another
// for client certificates.
class HubServer {
  public:
    // With `metrics`, every request it answers is counted there.
    HubServer(HubService &hub, const FleetReports &reports, const HubAuthorizer &auth, HubMetrics *metrics = nullptr)
        : m_hub(hub), m_reports(reports), m_auth(auth), m_metrics(metrics) {
        route();
    }

    // Answers GET /metrics too, from the metrics it was given; the pools' own
    // series only to a caller this listener's authorizer lets read them.
    void serveMetrics();

    // Lets a caller whom `readers` allows read GET /v1/pools as well, and
    // nothing else: an OIDC token on the key listener. One it doesn't is
    // answered 401, never 403, so a client fetches a new token and retries.
    void acceptPoolReaders(const HubAuthorizer &readers) { m_poolReaders = &readers; }

    // Starts listening; false, with the reason, when it can't.
    [[nodiscard]] bool listen(const HubListen &where, QString *error);
    // The port it listens on (the one picked, when asked for port 0).
    [[nodiscard]] quint16 port() const;

    // Reads the certificate files again, for the connections made from now on.
    // Certificates are renewed while the hub runs, so it does this every minute
    // itself. False when they can't be read, or the key isn't the certificate's:
    // the ones it has stay.
    bool reloadCertificates();

    // The largest push taken, in bytes.
    static constexpr qsizetype MaxBody = 16LL * 1024 * 1024;
    // The largest selection request taken, in bytes.
    static constexpr qsizetype MaxSelectBody = 1024LL * 1024;

  private:
    void route();
    // The answer for a caller who may not do all of these; none when it may.
    [[nodiscard]] std::optional<QHttpServerResponse> refusal(const QHttpServerRequest &request,
                                                             const std::vector<HubAction> &actions,
                                                             HubCaller *caller = nullptr) const;
    [[nodiscard]] QHttpServerResponse ingest(const QHttpServerRequest &request);
    [[nodiscard]] QHttpServerResponse pools(const QHttpServerRequest &request) const;
    [[nodiscard]] QHttpServerResponse status(const QHttpServerRequest &request) const;
    [[nodiscard]] QHttpServerResponse budget(const QHttpServerRequest &request) const;
    [[nodiscard]] QHttpServerResponse select(const QHttpServerRequest &request) const;
    [[nodiscard]] QHttpServerResponse health() const;

    HubService &m_hub;
    const FleetReports &m_reports;
    const HubAuthorizer &m_auth;
    HubMetrics *m_metrics;
    const HubAuthorizer *m_poolReaders = nullptr;
    HubListen m_where;
    QSslServer *m_tls = nullptr;  // m_server's, when it speaks TLS
    QTimer m_reload;
    QHttpServer m_server;
};
