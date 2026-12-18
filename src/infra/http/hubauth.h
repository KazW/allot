#pragma once

#include "domain/hub_policy.h"

#include <QString>
#include <QStringList>
#include <cstdint>
#include <utility>
#include <vector>

class QHttpServerRequest;
class SqliteHub;

// What the hub makes of a caller.
struct HubCaller {
    enum class Verdict : std::uint8_t {
        Allowed,
        Unknown,    // it doesn't say who it is, in a way that can be believed
        Forbidden,  // it is known, and may not do this
    };
    Verdict verdict = Verdict::Unknown;
    QString principal;
    // The machine it may push for; empty when any.
    QString machine;
    // What of the actions asked about it may not do, when it is Forbidden.
    std::vector<HubAction> refused;
    // Why it can't be believed, when it is Unknown and that can be said.
    QString reason;
    // Unknown only for now: what would prove it is being fetched, so asking
    // again in a moment may do.
    bool retryable = false;
};

// Who a request to the hub comes from, and whether it may do what it asks.
// Each listener has its own, so a proof that counts on one is never looked at
// on another.
class HubAuthorizer {
  public:
    HubAuthorizer() = default;
    HubAuthorizer(const HubAuthorizer &) = delete;
    HubAuthorizer &operator=(const HubAuthorizer &) = delete;
    HubAuthorizer(HubAuthorizer &&) = delete;
    HubAuthorizer &operator=(HubAuthorizer &&) = delete;
    virtual ~HubAuthorizer() = default;
    // Whether it may do every one of `actions`, all decided on one reading of
    // what lets it in: a policy changed meanwhile can't let through what no
    // single version of it allows.
    [[nodiscard]] virtual HubCaller access(const QHttpServerRequest &request,
                                           const std::vector<HubAction> &actions) const = 0;
    // What a caller nobody knows should show instead.
    [[nodiscard]] virtual QString needed() const = 0;
};

// "Authorization: Bearer alk_…" with a key in use: the principal is the key's
// name, and it may do everything.
class KeyAuthorizer : public HubAuthorizer {
  public:
    explicit KeyAuthorizer(const SqliteHub &keys) : m_keys(keys) {}
    [[nodiscard]] HubCaller access(const QHttpServerRequest &request,
                                   const std::vector<HubAction> &actions) const override;
    [[nodiscard]] QString needed() const override;

  private:
    const SqliteHub &m_keys;
};

// A client certificate. Only for a listener that has verified it already
// (HubListen::clientCaFile): this reads the name in it and asks the policy,
// and the agent of that name pushes for itself alone.
class CertificateAuthorizer : public HubAuthorizer {
  public:
    // `suffix` is the domain the agents' names are under.
    CertificateAuthorizer(const SqliteHub &policies, QString suffix)
        : m_policies(policies), m_suffix(std::move(suffix)) {}
    [[nodiscard]] HubCaller access(const QHttpServerRequest &request,
                                   const std::vector<HubAction> &actions) const override;
    [[nodiscard]] QString needed() const override;

    // The agent among a certificate's DNS names: the one label before the
    // suffix. Empty when none is NAME.suffix.
    [[nodiscard]] static QString agentIn(const QStringList &dnsNames, const QString &suffix);

  private:
    const SqliteHub &m_policies;
    QString m_suffix;
};
