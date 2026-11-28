#pragma once

#include "domain/scan_ledger.h"
#include "domain/usage.h"
#include "domain/usage_scanner.h"

#include <QHash>
#include <QString>

// Reads Claude Code transcripts (~/.claude/projects/<folder>/**/*.jsonl)
// incrementally into the ledger's store: each file is read from where the last scan
// stopped, so after the first run a scan only costs what was appended.
class Scanner : public UsageScanner {
  public:
    Scanner(ScanLedger &ledger, const QString &projectsDir);

    ScanResult scanAll(const ScanProgress &progress = {}) override;
    ScanResult scanFile(const QString &path) override;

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
    void rememberProject(const QString &folder, const QString &path, ScanBatch &batch);

    ScanLedger &m_ledger;
    QString m_root;
    QHash<QString, QString> m_projects;
};
