#pragma once

#include "domain/usage.h"
#include "domain/usage_source.h"

#include <QFile>
#include <QVector>
#include <QHash>
#include <QString>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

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
    // The folder name Claude Code gives a launch directory: every character
    // that is not an ASCII letter or digit becomes '-' (per UTF-16 unit, as its
    // JavaScript does). The one place the rule lives.
    static QString folderKey(const QString &directory);
    // Whether a stored project path can be what a folder is: it encodes to the
    // folder, or it is the project a worktree launched there belongs to.
    static bool pathFitsFolder(const QString &path, const QString &folder);

  private:
    [[nodiscard]] QString folderOf(const QString &path) const;
    static QString projectFor(const UsageCursor &cursor, const QString &folder);
    void rememberProject(UsageCursor &cursor, const QString &folder, const QString &path, ScanBatch &batch);
    [[nodiscard]] QString folderPrefix(const QString &folder) const;
    ScanResult scanFile(const std::string &unit, UsageCursor &cursor, const BatchSink &sink);
    // The start of a full scan: clears its state and picks the folders to repair.
    void beginRepair(UsageCursor &cursor);
    // A transcript that grew or shrank since the last scan.
    struct PendingFile {
        QString path;
        std::int64_t size = 0;
    };
    [[nodiscard]] QVector<PendingFile> pendingFiles(const std::map<std::string, std::int64_t> &offsets,
                                                    std::int64_t *total) const;

    // One transcript being read: its folder, where the read started, whether
    // the folder's project path is settled, and the folders' paths as they
    // were. They are restored if the batch is refused, since what it learned
    // of folders goes with it; copied only when a folder is learned (the
    // first transcript of a folder), not for every transcript.
    struct FileRead {
        QString folder;
        std::int64_t offset = 0;
        bool settled = false;
        std::optional<std::map<std::string, std::string>> projectsBefore;
    };
    // Reads the file's complete lines into the batch; returns the position
    // after the last one.
    std::int64_t readLines(QFile &file, FileRead &read, UsageCursor &cursor, ScanBatch &batch);
    // The folder's last file: stores the path a repair settled on.
    void finishRepair(FileRead &read, UsageCursor &cursor, ScanBatch &batch);

    QString m_root;
    // A repair of folders whose stored path cannot be right (an older version
    // took a cwd the agent had cd'd to): their files are read again, and the
    // new path is stored with the last of them, so a failure part-way leaves
    // the folder suspect and the repair starts over.
    std::set<std::string> m_repair;
    std::set<std::string> m_skipped;  // folders with a file that could not be read this scan
    std::string m_withhold;           // the folder whose link waits for its last file
    std::map<std::string, ProjectLink> m_deferred;
};
