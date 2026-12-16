#pragma once

#include "domain/reading.h"
#include "domain/usage.h"
#include "domain/usage_source.h"
#include "infra/plain/lines.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Reads Claude Code transcripts (~/.claude/projects/<folder>/**/*.jsonl)
// incrementally: each file is read from where the cursor says the last scan
// stopped, so after the first run a scan only costs what was appended. No Qt:
// it also has to run where Qt isn't installed.
class Scanner : public UsageSource {
  public:
    // The readings in the message that says a limit was hit, from its text, time
    // and session. The message names a time zone, which the standard library
    // can't look up, so whoever builds the scanner passes this in.
    using LimitReader =
        std::function<std::vector<Reading>(const std::string &text, std::int64_t ts, const std::string &session)>;

    explicit Scanner(const std::string &projectsDir, LimitReader limits = {});

    ScanResult scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress = {}) override;
    ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) override;

    // One transcript line to a Message, or false when the line isn't a
    // billable assistant response. Pure, so the tests can feed it lines.
    static bool parseLine(std::string_view line, Message &message, std::string *cwd = nullptr);
    // A session started in a Claude Code worktree (<project>/.claude/worktrees/x)
    // is charged to the project it belongs to.
    static std::string canonicalProject(const std::string &cwd);
    // Best effort when no line in a folder names its cwd: Claude Code's folder
    // name is the path with '/' turned into '-', which is lossy.
    static std::string decodeFolder(const std::string &folder);
    // The folder name Claude Code gives a launch directory: every character
    // that is not an ASCII letter or digit becomes '-' (per UTF-16 unit, as its
    // JavaScript does). The one place the rule lives.
    static std::string folderKey(const std::string &directory);
    // Whether a stored project path can be what a folder is: it encodes to the
    // folder, or it is the project a worktree launched there belongs to.
    static bool pathFitsFolder(const std::string &path, const std::string &folder);

  private:
    [[nodiscard]] std::string folderOf(const std::string &path) const;
    static std::string projectFor(const UsageCursor &cursor, const std::string &folder);
    void rememberProject(UsageCursor &cursor, const std::string &folder, const std::string &path, ScanBatch &batch);
    [[nodiscard]] std::string folderPrefix(const std::string &folder) const;
    ScanResult scanFile(const std::string &unit, UsageCursor &cursor, const BatchSink &sink);
    // The start of a full scan: clears its state and picks the folders to repair.
    void beginRepair(UsageCursor &cursor);
    // A transcript that grew or shrank since the last scan.
    struct PendingFile {
        std::string path;
        std::int64_t size = 0;
    };
    [[nodiscard]] std::vector<PendingFile> pendingFiles(const std::map<std::string, std::int64_t> &offsets,
                                                        std::int64_t *total, int *unread) const;

    // One transcript being read: its folder, how far it has been read, whether
    // the folder's project path is settled, and the folders' paths as they
    // were before this batch. They are restored if the batch is refused, since what it learned
    // of folders goes with it; copied only when a folder is learned (the
    // first transcript of a folder), not for every transcript.
    struct FileRead {
        std::string path;
        std::int64_t size = 0;
        std::string folder;
        std::int64_t offset = 0;
        bool settled = false;
        std::optional<std::map<std::string, std::string>> projectsBefore;
    };
    // Reads and hands over the rest of a transcript, a batch at a time.
    ScanResult scanBatches(std::istream &file, FileRead &state, UsageCursor &cursor, const BatchSink &sink);
    // Reads complete lines into the batch until it is full or the file has no
    // more, and moves the read past them. Says what it stopped at: Complete
    // when the batch is full.
    Plain::Line readLines(std::istream &file, FileRead &read, UsageCursor &cursor, ScanBatch &batch);
    // The readings in a line that says a limit was hit.
    [[nodiscard]] std::vector<Reading> limitHits(std::string_view line) const;
    // Takes the folder's project path from a line's cwd, if it names it.
    void settleProject(const std::string &cwd, FileRead &read, UsageCursor &cursor, ScanBatch &batch);
    // The end of the folder's last file: stores the path a repair settled on.
    void finishRepair(FileRead &read, UsageCursor &cursor, ScanBatch &batch);

    std::string m_root;
    LimitReader m_limits;
    // A repair of folders whose stored path cannot be right (an older version
    // took a cwd the agent had cd'd to): their files are read again, and the
    // new path is stored with the last of them, so a failure part-way leaves
    // the folder suspect and the repair starts over.
    std::set<std::string> m_repair;
    std::set<std::string> m_skipped;  // folders with a file that could not be read this scan
    std::string m_withhold;           // the folder whose link waits for its last file
    std::map<std::string, ProjectLink> m_deferred;
};
