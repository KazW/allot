#include "infra/http/fleetcache.h"

#include "infra/http/hubclient.h"
#include "infra/plain/filelock.h"
#include "qtstd.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUrl>

QString FleetCacheFiles::statusFile(const std::string &provider, const std::string &account) {
    const auto encoded = [](const std::string &text) {
        return QString::fromLatin1(QUrl::toPercentEncoding(toQt(text)));
    };
    return "status-" + encoded(provider) + "-" + encoded(account) + ".json";
}

std::optional<FleetCached> FleetCacheFiles::load(const QString &file) const {
    QFile in(QDir(m_folder).filePath(file));
    if (!in.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonObject json = QJsonDocument::fromJson(in.readAll()).object();
    const QJsonObject payload = json.value("payload").toObject();
    if (payload.isEmpty() || !json.value("fetchedAt").isDouble())
        return std::nullopt;
    const QByteArray text = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    return FleetCached{text.toStdString(), fleetPoolRefs(text),
                       static_cast<std::int64_t>(json.value("fetchedAt").toDouble())};
}

bool FleetCacheFiles::save(const QString &file, const FleetCached &read) const {
    // The root first: made on the way to the other, it would be open to others.
    if (!Plain::makePrivateFolder(toStd(m_root)) || !Plain::makePrivateFolder(toStd(m_folder)))
        return false;
    const QJsonObject payload = QJsonDocument::fromJson(QByteArray::fromStdString(read.payload)).object();
    const QJsonObject json{{"fetchedAt", static_cast<qint64>(read.fetchedAt)}, {"payload", payload}};
    QSaveFile out(QDir(m_folder).filePath(file));
    return out.open(QIODevice::WriteOnly) && out.setPermissions(QFile::ReadOwner | QFile::WriteOwner)
           && out.write(QJsonDocument(json).toJson(QJsonDocument::Compact)) >= 0 && out.commit();
}

std::optional<FleetCached> FleetCacheFiles::loadPools() const { return load("pools.json"); }

bool FleetCacheFiles::savePools(const FleetCached &pools) { return save("pools.json", pools); }

std::optional<FleetCached> FleetCacheFiles::loadStatus(const std::string &provider, const std::string &account) const {
    return load(statusFile(provider, account));
}

bool FleetCacheFiles::saveStatus(const std::string &provider, const std::string &account, const FleetCached &status) {
    return save(statusFile(provider, account), status);
}
