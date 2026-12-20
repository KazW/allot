#pragma once

#include "domain/fleet.h"
#include "domain/push_outbox.h"

#include <QByteArray>

#include <QString>
#include <optional>

// The hub this machine pushes to, kept in ~/.config/allot/hub (mode 0600):
// {"url": "https://allot.example", "key": "alk_…", "ca": "/path/ca.pem"}.
// "ca" is optional: a CA bundle to trust besides the system's.
struct HubConnection {
    QString url;
    QString key;
    QString ca;
};

// The connection, if one is set. A file that can't be read, isn't one, or that
// others can read (it holds a key) is an error, not "none".
[[nodiscard]] std::optional<HubConnection> loadHubConnection(QString *error);
[[nodiscard]] bool saveHubConnection(const HubConnection &connection, QString *error);
// Forgets the connection; true when there is none afterwards.
[[nodiscard]] bool forgetHubConnection();

// Names the connection (its address and key) without giving the key away:
// what one hub answered is never taken for another's, or for another key's.
[[nodiscard]] QString hubConnectionId(const HubConnection &connection);

// Sends pushes over HTTP(S), waiting at most `timeoutMs` for each.
class HttpHubClient : public HubClient {
  public:
    explicit HttpHubClient(HubConnection connection, int timeoutMs = 15000)
        : m_connection(std::move(connection)), m_timeoutMs(timeoutMs) {}
    Outcome send(const IngestBatch &batch) override;

  private:
    HubConnection m_connection;
    int m_timeoutMs;
};

// Reads the fleet from the hub (GET /v1/pools, /v1/status), waiting at most
// `timeoutMs` for each whole answer, however slowly it comes.
class HttpFleetSource : public FleetSource {
  public:
    explicit HttpFleetSource(HubConnection connection, int timeoutMs = 5000)
        : m_connection(std::move(connection)), m_timeoutMs(timeoutMs) {}
    FleetFetch pools() override;
    FleetFetch status(const std::string &provider, const std::string &account) override;

  private:
    FleetFetch get(const QString &pathAndQuery);
    HubConnection m_connection;
    int m_timeoutMs;
};

// The pools a /v1/pools payload lists.
[[nodiscard]] std::vector<FleetPoolRef> fleetPoolRefs(const QByteArray &payload);
