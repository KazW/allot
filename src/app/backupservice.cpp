#include "app/backupservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace {
constexpr std::int64_t Day = 86'400'000;
constexpr std::int64_t RetryAfter = 600'000;  // ten minutes

int kept(BackupKind kind) {
    switch (kind) {
    case BackupKind::Daily:
        return BackupService::DailyKept;
    case BackupKind::PreMigration:
        return BackupService::PreMigrationKept;
    case BackupKind::PreRestore:
        return BackupService::PreRestoreKept;
    default:
        return 0;
    }
}

constexpr std::array kKinds{BackupKind::Daily, BackupKind::PreMigration, BackupKind::PreRestore};

// Newest first, whatever order the store listed them in.
std::vector<BackupEntry> newestFirst(std::vector<BackupEntry> entries) {
    std::stable_sort(entries.begin(), entries.end(),
                     [](const BackupEntry &a, const BackupEntry &b) { return a.at > b.at; });
    return entries;
}

// Whether `file`, a name or a path, is the copy `entry`.
[[nodiscard]] bool names(const std::string &file, const BackupEntry &entry) {
    const std::size_t slash = file.find_last_of('/');
    return !file.empty() && file.substr(slash == std::string::npos ? 0 : slash + 1) == entry.name;
}
}  // namespace

std::vector<BackupEntry> BackupService::list() const { return newestFirst(m_store.list()); }

bool BackupService::staleAtStartup(std::int64_t now) const {
    const std::vector<BackupEntry> entries = list();
    // The newest, so one made just before a restart (or by a migration) counts.
    ALLOT_EXPECT(entries.empty() || entries.front().at >= entries.back().at);
    return entries.empty() || now - entries.front().at > Day;
}

Outcome BackupService::prune(const std::string &fresh, const std::string &keep) {
    const std::vector<BackupEntry> entries = list();
    std::string failed;
    for (const BackupKind kind : kKinds) {
        int seen = 0;
        for (const BackupEntry &entry : entries) {
            // The copy just made stays even when a skewed clock sorts it below older ones,
            // and so does the one a restore is about to read.
            if (entry.kind != kind || ++seen <= kept(kind) || entry.name == fresh || names(keep, entry))
                continue;
            if (const Outcome removed = m_store.remove(entry); !removed.ok() && failed.empty())
                failed = removed.error;
        }
    }
    return failed.empty() ? Outcome{} : Outcome::failure(failed);
}

BackupMade BackupService::backUp(BackupKind kind, int version, const std::string &keep) {
    BackupMade made = m_store.create(kind, version, m_clock.now());
    if (!made.outcome.ok())
        return made;  // nothing is deleted without a new copy to stand in for it
    // A copy that succeeded names itself and says what it is.
    ALLOT_EXPECT(!made.entry.name.empty() && made.entry.kind == kind);
    made.pruneOutcome = prune(made.entry.name, keep);
    return made;
}

BackupResult BackupService::tick() {
    const std::int64_t now = m_clock.now();
    if (now < m_retryAt || !m_store.databaseExists())
        return {};
    const std::int64_t day = m_calendar.dayOf(now);
    if (!m_started && !staleAtStartup(now)) {
        m_started = true;
        m_day = day;
        return {};
    }
    if (m_started && day == m_day)
        return {};
    const BackupMade made = backUp(BackupKind::Daily);
    if (!made.outcome.ok()) {
        // From when it failed, not from when it began: a slow copy that fails is not tried again at once.
        m_retryAt = m_clock.now() + RetryAfter;
        return {BackupProblem::BackupFailed, made.outcome.error};
    }
    m_started = true;
    m_day = day;
    return made.pruneOutcome.ok() ? BackupResult{} : BackupResult{BackupProblem::PruneFailed, made.pruneOutcome.error};
}

BackupResult BackupService::beforeMigration(int version) {
    const BackupMade made = backUp(BackupKind::PreMigration, version);
    if (!made.outcome.ok())
        return {BackupProblem::MigrationBackupFailed, made.outcome.error};
    // Failing to delete an old copy doesn't stop the migration: the new one is safe.
    ALLOT_EXPECT(made.entry.kind == BackupKind::PreMigration);
    return {};
}

BackupResult BackupService::restore(const std::string &file) {
    if (m_daemon.running())
        return {BackupProblem::DaemonRunning, {}};
    if (m_store.databaseExists()) {
        const BackupMade saved = backUp(BackupKind::PreRestore, 0, file);
        if (!saved.outcome.ok())
            return {BackupProblem::KeepFailed, saved.outcome.error};
    }
    const Outcome restored = m_store.restore(file);
    return restored.ok() ? BackupResult{} : BackupResult{BackupProblem::RestoreFailed, restored.error};
}
