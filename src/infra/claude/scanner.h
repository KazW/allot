#pragma once

#include "domain/usage.h"
#include "domain/usage_source.h"

#include <QHash>
#include <QString>

// Reads Claude Code transcripts (~/.claude/projects/<folder>/**/*.jsonl)
// incrementally: each file is read from where the cursor says the last scan
// stopped, so after the first run a scan only costs what was appended.
class Scanner : public UsageSource {
  public:
    explicit Scanner(const QString &projectsDir);

    ScanResult scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress = {}) override;
    ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) override;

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
    static QString projectFor(const UsageCursor &cursor, const QString &folder);
    static void rememberProject(UsageCursor &cursor, const QString &folder, const QString &path, ScanBatch &batch);

    QString m_root;
};
