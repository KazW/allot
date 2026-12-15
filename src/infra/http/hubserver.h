#pragma once

#include <QHostAddress>
#include <QHttpServer>
#include <QString>

class FleetReports;
class HubAuthorizer;
class HubService;

// Where the hub listens: what it needs to start, and nothing else (its keys,
// account names and everything that can change while it runs are in its
// database). Without a certificate it speaks plain HTTP, for a proxy in front
// of it to terminate TLS.
struct HubListen {
    QHostAddress address = QHostAddress::LocalHost;
    quint16 port = 17300;
    QString certFile;
    QString keyFile;
};

// The hub's HTTP API:
//   GET  /v1/health  {"ok": true}, with no key
//   POST /v1/ingest  a machine's push (see hubjson.h); answers what was taken
//   GET  /v1/pools   each pool's headroom, and the one to route work to
//   GET  /v1/status?provider=P&account=A  the account's report over every machine
// Every call but health needs "Authorization: Bearer alk_…".
class HubServer {
  public:
    HubServer(HubService &hub, const FleetReports &reports, const HubAuthorizer &auth)
        : m_hub(hub), m_reports(reports), m_auth(auth) {
        route();
    }

    // Starts listening; false, with the reason, when it can't.
    [[nodiscard]] bool listen(const HubListen &where, QString *error);
    // The port it listens on (the one picked, when asked for port 0).
    [[nodiscard]] quint16 port() const;

    // The largest push taken, in bytes.
    static constexpr qsizetype MaxBody = 16LL * 1024 * 1024;

  private:
    void route();
    [[nodiscard]] bool authorized(const QHttpServerRequest &request) const;
    [[nodiscard]] QHttpServerResponse ingest(const QHttpServerRequest &request);
    [[nodiscard]] QHttpServerResponse pools(const QHttpServerRequest &request) const;
    [[nodiscard]] QHttpServerResponse status(const QHttpServerRequest &request) const;

    HubService &m_hub;
    const FleetReports &m_reports;
    const HubAuthorizer &m_auth;
    QHttpServer m_server;
};
