#include "infra/agy/jsonfile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

namespace {
// Far more than a config file holds; a bigger one is not what it claims to be.
constexpr qint64 MaxConfigBytes = 4LL * 1024 * 1024;
}

namespace AgyJson {
Loaded load(const QString &path) {
    Loaded loaded;
    QFile file(path);
    if (!file.exists())
        return loaded;
    loaded.exists = true;
    QJsonParseError parse;
    QJsonDocument doc;
    if (file.size() <= MaxConfigBytes && file.open(QIODevice::ReadOnly))
        doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (!doc.isObject())
        loaded.error = QStringLiteral("%1 isn't readable JSON, so allot left it alone").arg(path);
    else
        loaded.object = doc.object();
    return loaded;
}

bool store(const QString &path, const QJsonObject &object, QString *error) {
    if (object.isEmpty()) {
        if (QFile::exists(path) && !QFile::remove(path)) {
            *error = QStringLiteral("Can't remove %1").arg(path);
            return false;
        }
        return true;
    }
    const QString backup = path + ".allot-backup";
    if (QFile::exists(path) && !QFile::exists(backup))
        static_cast<void>(QFile::copy(path, backup));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(object).toJson(QJsonDocument::Indented)) < 0
        || !file.commit()) {
        *error = QStringLiteral("Can't write %1").arg(path);
        return false;
    }
    return true;
}
}
