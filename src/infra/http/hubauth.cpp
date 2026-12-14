#include "infra/http/hubauth.h"

#include "infra/http/hubkeys.h"
#include "infra/sqlite/hubstore.h"

#include <QHttpHeaders>
#include <QHttpServerRequest>

std::optional<QString> KeyAuthorizer::principal(const QHttpServerRequest &request) const {
    const QByteArray header = request.headers().value(QHttpHeaders::WellKnownHeader::Authorization).toByteArray();
    const QByteArray scheme = "Bearer ";
    if (!header.startsWith(scheme))
        return std::nullopt;
    const QString key = QString::fromLatin1(header.mid(scheme.size()).trimmed());
    if (!key.startsWith("alk_"))
        return std::nullopt;
    return m_keys.keyNamed(hubKeyHash(key));
}
