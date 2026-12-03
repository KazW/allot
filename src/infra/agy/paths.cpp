#include "infra/agy/paths.h"

#include "infra/paths.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace AgyPaths {
QString dir() {
    const QString given = qEnvironmentVariable("ALLOT_AGY_DIR");
    return given.isEmpty() ? QDir::homePath() + "/.gemini" : given;
}

QString config() { return dir() + "/config"; }
QString hooks() { return config() + "/hooks.json"; }
QString mcpConfig() { return config() + "/mcp_config.json"; }
QString skillFolder() { return QDir::homePath() + "/.agents/skills/allot-budget"; }

QString cli() { return dir() + "/antigravity-cli"; }
QString brain() { return cli() + "/brain"; }
QString summaries() { return cli() + "/conversation_summaries.db"; }

QString binary() {
    const QString given = qEnvironmentVariable("ALLOT_AGY_BIN");
    if (!given.isEmpty()) {
        const QFileInfo file(given);
        return file.isFile() && file.isExecutable() ? file.absoluteFilePath() : QString();
    }
    return QStandardPaths::findExecutable("agy");
}

QString usageCache() { return Paths::stateDir() + "/agy-usage.json"; }

bool installed() { return QFileInfo(cli()).isDir() || !binary().isEmpty(); }
}
