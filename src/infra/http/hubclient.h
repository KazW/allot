#pragma once

#include "domain/push_outbox.h"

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
