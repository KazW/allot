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
    if (file.size() <= MaxConfigBytes && file.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = file.readAll();
        // agy creates its config as an empty file when it migrates: that is an
        // empty object, not unreadable JSON.
        // Only when the whole file was read: a failed read is not an empty file.
        if (bytes.size() == file.size() && bytes.trimmed().isEmpty())
            return loaded;
        doc = QJsonDocument::fromJson(bytes, &parse);
    }
    if (!doc.isObject())
        loaded.error = QStringLiteral("%1 isn't readable JSON, so allot left it alone").arg(path);
    else
        loaded.object = doc.object();
    return loaded;
}

bool store(const QString &path, const QJsonObject &object, QString *error) {
    // A file that had content or was agy's own (allot kept a backup of it) stays,
    // as an empty object; only a file allot itself created goes.
    if (object.isEmpty() && !QFile::exists(path + ".allot-backup")) {
        if (QFile::exists(path) && !QFile::remove(path)) {
            *error = QStringLiteral("Can't remove %1").arg(path);
            return false;
        }
        return true;
    }
    const QString backup = path + ".allot-backup";
    // Without the promised copy of what was there, nothing is written.
    if (QFile::exists(path) && !QFile::exists(backup) && !QFile::copy(path, backup)) {
        *error = QStringLiteral("Can't keep a backup of %1, so allot left it alone").arg(path);
        return false;
    }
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
