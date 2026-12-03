#pragma once

#include <QJsonObject>
#include <QString>

// agy's config files (hooks.json, mcp_config.json) are the user's: allot reads
// them whole, changes only its own entries, and writes them back atomically.
namespace AgyJson {
struct Loaded {
    QJsonObject object;  // empty when the file is missing
    bool exists = false;
    QString error;  // set when the file is there but is not a JSON object allot can read
};

// A file that is not readable JSON is left alone: the error says so.
Loaded load(const QString &path);
// Writes the object (indented) through a temporary file and a rename. The
// first time a file that already exists is written, a copy of it is kept as
// <path>.allot-backup. An empty object removes the file instead: allot only
// ever leaves one empty when it took out the last of its own entries.
bool store(const QString &path, const QJsonObject &object, QString *error);
}
