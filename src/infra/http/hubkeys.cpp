#include "infra/http/hubkeys.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QRandomGenerator>
#include <algorithm>

QString newHubKey() {
    QByteArray bytes(32, '\0');
    QRandomGenerator *random = QRandomGenerator::system();
    std::generate(bytes.begin(), bytes.end(), [random] { return static_cast<char>(random->bounded(256)); });
    return QStringLiteral("alk_")
           + QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString hubKeyHash(const QString &key) {
    return QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex());
}
