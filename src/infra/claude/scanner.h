#pragma once

#include "domain/usage.h"

#include <QHash>
#include <QString>
#include <functional>

class SqliteStore;

struct ScanResult {
    int files = 0;     // transcripts that had something new
    qint64 bytes = 0;  // bytes read
    int messages = 0;  // responses written (new or updated)
};

// Reads Claude Code transcripts (~/.claude/projects/<folder>/**/*.jsonl)
// incrementally into the store: each file is read from where the last scan
// stopped, so after the first run a scan only costs what was appended.
class Scanner {
  public:
    Scanner(SqliteStore &store, const QString &projectsDir);

    using Progress = std::function<void(qint64 done, qint64 total)>;
    ScanResult scanAll(const Progress &progress = {});
    ScanResult scanFile(const QString &path);

    // One transcript line to a Message, or false when the line isn't a
    // billable assistant response. Pure, so the tests can feed it lines.
    static bool parseLine(const QByteArray &line, Message &message, QString *cwd = nullptr);
    // A session started in a Claude Code worktree (<project>/.claude/worktrees/x)
    // is charged to the project it belongs to.
    static QString canonicalProject(const QString &cwd);
    // Best effort when no line in a folder names its cwd: Claude Code's folder
    // name is the path with '/' turned into '-', which is lossy.
    static QString decodeFolder(const QString &folder);

  private:
    [[nodiscard]] QString folderOf(const QString &path) const;
    [[nodiscard]] QString projectFor(const QString &folder) const;
    void rememberProject(const QString &folder, const QString &path);

    SqliteStore &m_store;
    QString m_root;
    QHash<QString, QString> m_projects;
};
