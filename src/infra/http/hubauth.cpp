#include "infra/http/hubauth.h"

#include "infra/http/hubkeys.h"
#include "infra/http/hubpolicy.h"
#include "infra/sqlite/hubstore.h"
#include "qtstd.h"

#include <QHttpHeaders>
#include <QHttpServerRequest>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <algorithm>
#include <iterator>

HubCaller KeyAuthorizer::access(const QHttpServerRequest &request, const std::vector<HubAction> & /*actions*/) const {
    const QByteArray header = request.headers().value(QHttpHeaders::WellKnownHeader::Authorization).toByteArray();
    const QByteArray scheme = "Bearer ";
    if (!header.startsWith(scheme))
        return {};
    const QString key = QString::fromLatin1(header.mid(scheme.size()).trimmed());
    if (!key.startsWith("alk_"))
        return {};
    const std::optional<QString> name = m_keys.keyNamed(hubKeyHash(key));
    return name ? HubCaller{HubCaller::Verdict::Allowed, *name, {}, {}, {}} : HubCaller{};
}

QString KeyAuthorizer::needed() const { return QStringLiteral("A valid key is needed: Authorization: Bearer alk_…"); }

QString CertificateAuthorizer::agentIn(const QStringList &dnsNames, const QString &suffix) {
    const QString ending = suffix.startsWith('.') ? suffix : "." + suffix;
    for (const QString &name : dnsNames) {
        const QString label = name.chopped(std::min(name.size(), ending.size()));
        if (name.endsWith(ending, Qt::CaseInsensitive) && !label.isEmpty() && !label.contains('.')
            && !label.contains('*'))
            return label.toLower();
    }
    return {};
}

HubCaller CertificateAuthorizer::access(const QHttpServerRequest &request,
                                        const std::vector<HubAction> &actions) const {
    const QSslCertificate certificate = request.sslConfiguration().peerCertificate();
    const QString agent = agentIn(certificate.subjectAlternativeNames().values(QSsl::DnsEntry), m_suffix);
    if (agent.isEmpty())
        return {};
    // Read each time, so a new policy counts from the next request, and once
    // for all the actions. One that can't be read lets nobody in.
    QString problem;
    const std::optional<HubPolicy> policy = parseHubPolicy(m_policies.policy().toUtf8(), &problem);
    HubCaller caller{HubCaller::Verdict::Allowed, agent, agent, {}, {}};
    std::copy_if(actions.cbegin(), actions.cend(), std::back_inserter(caller.refused),
                 [&policy, &agent](HubAction action) { return !policy || !policy->allows(toStd(agent), action); });
    if (!policy || !caller.refused.empty())
        caller.verdict = HubCaller::Verdict::Forbidden;
    return caller;
}

QString CertificateAuthorizer::needed() const {
    return QStringLiteral("A client certificate is needed, with a DNS name under %1").arg(m_suffix);
}
