#pragma once

#include "infra/http/hubauth.h"

#include <QByteArray>
#include <QList>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

class Clock;

// Where the hub takes OIDC tokens from, for reading GET /v1/pools.
struct OidcConfig {
    QString issuer;         // the "iss" a token must have; discovery is under it
    QStringList audiences;  // a token's "aud" names one of these
    QString caCertFile;     // more authorities for the issuer's HTTPS, PEM
    QString jwksUrl;        // the keys' URL; empty: what discovery says
    QString jwksCacheFile;  // the keys last fetched, kept across restarts
};

// Gets a URL's body, for discovery and the keys.
class OidcFetcher {
  public:
    OidcFetcher() = default;
    OidcFetcher(const OidcFetcher &) = delete;
    OidcFetcher &operator=(const OidcFetcher &) = delete;
    OidcFetcher(OidcFetcher &&) = delete;
    OidcFetcher &operator=(OidcFetcher &&) = delete;
    virtual ~OidcFetcher() = default;
    // The body of a 2xx answer; none, with the reason, otherwise.
    [[nodiscard]] virtual std::optional<QByteArray> get(const QUrl &url, QString *error) = 0;
};

// Over HTTP(S), waiting at most `timeoutMs` for an answer, trusting the
// system's authorities and `extraAuthorities`.
class NetworkFetcher : public OidcFetcher {
  public:
    explicit NetworkFetcher(const QList<QSslCertificate> &extraAuthorities = {}, int timeoutMs = 5000);
    [[nodiscard]] std::optional<QByteArray> get(const QUrl &url, QString *error) override;

  private:
    QSslConfiguration m_tls;
    int m_timeoutMs;
};

// The certificates in a PEM file; false, with the reason, when it can't be
// read or has none.
[[nodiscard]] bool loadAuthorities(const QString &path, QList<QSslCertificate> *certificates, QString *error);

// One key of a JWKS, ready to verify with.
struct OidcKey;

// Checks OIDC bearer tokens (JWTs): signed with RS256 or ES256 by a key of the
// issuer's JWKS, from the issuer, for one of the audiences, and current. The
// keys are fetched at start, every 15 minutes, and again (at most every 30
// seconds) when a token names a key it doesn't have.
class OidcVerifier {
  public:
    OidcVerifier(OidcConfig config, OidcFetcher &fetcher, const Clock &clock);
    OidcVerifier(const OidcVerifier &) = delete;
    OidcVerifier &operator=(const OidcVerifier &) = delete;
    OidcVerifier(OidcVerifier &&) = delete;
    OidcVerifier &operator=(OidcVerifier &&) = delete;
    ~OidcVerifier();

    struct Result {
        bool valid = false;
        QString subject;  // "sub", when valid
        QString error;    // why not, when not
    };
    [[nodiscard]] Result verify(const QByteArray &text);

    // Reads the keys kept in the cache file; false when there are none.
    bool loadCache();
    // Fetches the keys now (discovering where they are first, unless the
    // config says); false, with the reason, when it can't: the ones it has stay.
    bool refresh(QString *error);
    // Refreshes every RefreshEvery from now on.
    void refreshPeriodically();

    [[nodiscard]] std::size_t keyCount() const { return m_keys.size(); }

    // The longest token looked at, in bytes.
    static constexpr qsizetype MaxToken = 16LL * 1024;
    // How far a token's times may be off the hub's clock, in seconds.
    static constexpr std::int64_t Leeway = 60;
    // The least time between two refreshes asked for by unknown keys, in ms.
    static constexpr std::int64_t Cooldown = 30'000;
    static constexpr int RefreshEvery = 15 * 60 * 1000;

  private:
    [[nodiscard]] bool installKeys(const QByteArray &jwks, QString *error);
    [[nodiscard]] std::vector<const OidcKey *> keysFor(const QString &alg, const std::optional<QString> &kid) const;
    // Refreshes when the last refresh is longer than the cooldown ago and none is running.
    bool refreshIfDue();

    OidcConfig m_config;
    OidcFetcher &m_fetcher;
    const Clock &m_clock;
    std::vector<std::unique_ptr<OidcKey>> m_keys;
    QUrl m_jwksUrl;
    std::optional<std::int64_t> m_lastRefresh;
    bool m_refreshing = false;
    QTimer m_timer;
};

// "Authorization: Bearer <jwt>" that the verifier takes: the principal is the
// token's subject, and it may read. A key ("alk_…") or no bearer is no proof.
class OidcAuthorizer : public HubAuthorizer {
  public:
    explicit OidcAuthorizer(OidcVerifier &verifier) : m_verifier(&verifier) {}
    [[nodiscard]] HubCaller access(const QHttpServerRequest &request,
                                   const std::vector<HubAction> &actions) const override;
    [[nodiscard]] QString needed() const override;

  private:
    OidcVerifier *m_verifier;
};
