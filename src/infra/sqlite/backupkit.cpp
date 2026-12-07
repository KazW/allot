#include "infra/sqlite/backupkit.h"

#include "infra/paths.h"

#include "qtstd.h"

#include <QFileInfo>

BackupKit::BackupKit()
    : m_store(Paths::database(), Paths::backups()), m_service({m_store, m_clock, m_calendar, m_daemon}) {}

BackupKit::BackupKit(const QString &database)
    : m_store(database, QFileInfo(database).absolutePath() + "/backups"),
      m_service({m_store, m_clock, m_calendar, m_daemon}) {}

QString backupProblemText(const BackupResult &result) {
    QString detail = toQt(result.detail);
    switch (result.problem) {
    case BackupProblem::BackupFailed:
        return "Couldn't back up the database: " + detail;
    case BackupProblem::PruneFailed:
        return "Backed up, but couldn't delete old copies: " + detail;
    case BackupProblem::MigrationBackupFailed:
        return "Couldn't back up the database before migrating it, so it was left as it is: " + detail;
    case BackupProblem::DaemonRunning:
        return QStringLiteral("The daemon is running; stop it first (systemctl --user stop allot)");
    case BackupProblem::KeepFailed:
        return "Couldn't keep the current database first, so nothing was restored: " + detail;
    case BackupProblem::RestoreFailed:
        return detail;
    case BackupProblem::None:
    default:
        return {};
    }
}
