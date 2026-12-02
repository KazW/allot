#pragma once

#include "domain/fit_cache.h"
#include "domain/notification_log.h"
#include "domain/scan_ledger.h"
#include "domain/usage_store.h"

#include <QSqlDatabase>
#include <QString>
#include <cstdint>

// One SQLite connection to allot's database. The window, the daemon, the
// hook, and the status line all open it at once, so it runs in WAL mode with
// a busy timeout, and every store gets its own named connection (Qt's SQL
// connections can't be shared across threads). It implements every port that
// keeps its state in the database.
class SqliteStore : public UsageStore, public FitCache, public NotificationLog, public ScanLedger {
  public:
    explicit SqliteStore(const QString &path = {});
    ~SqliteStore() override;
    SqliteStore(const SqliteStore &) = delete;
    SqliteStore &operator=(const SqliteStore &) = delete;
    SqliteStore(SqliteStore &&) = delete;
    SqliteStore &operator=(SqliteStore &&) = delete;

    [[nodiscard]] bool ok() const { return m_error.isEmpty(); }
    [[nodiscard]] QString error() const { return m_error; }
    QSqlDatabase &db() { return m_db; }

    [[nodiscard]] QVector<Message> messages(const QString &provider, std::int64_t since) const override;
    [[nodiscard]] QVector<ProjectTotal> projectTotals(const QString &provider) const override;
    [[nodiscard]] std::int64_t lastMessageAt(const QString &provider, const QString &session) const override;
    [[nodiscard]] std::int64_t firstMessageAt(const QString &provider) const override;
    [[nodiscard]] QVector<Reading> readings(const ReadingQuery &query) const override;
    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series) const override;
    [[nodiscard]] QVector<SessionAccount> sessionAccounts(const QString &provider) const override;
    bool insertReading(const Reading &reading) override;
    bool writeReading(const Reading &reading, bool *failed);
    void recordSession(const SessionAccount &session) override;

    [[nodiscard]] CachedFit load(const QString &provider, const QString &account, const QString &window) const override;
    void save(const QString &provider, const QString &account, const QString &window, const CachedFit &cached) override;
    [[nodiscard]] WindowShares loadShares(const QString &provider, const QString &account,
                                          const QString &window) const override;
    WindowShares saveShares(const QString &provider, const QString &account, const QString &window,
                            const WindowShares &shares, double reading = -1) override;

    bool firstTime(const Alert &alert) override;

    [[nodiscard]] std::int64_t offset(const QString &path) const override;
    [[nodiscard]] QHash<QString, std::int64_t> offsets() const override;
    [[nodiscard]] QHash<QString, QString> projectFolders(const QString &provider) const override;
    int commit(const ScanBatch &batch) override;

  private:
    bool migrate();
    [[nodiscard]] QString meta(const QString &key) const;
    void setMeta(const QString &key, const QString &value);

    QString m_name;
    QString m_error;
    QSqlDatabase m_db;
};
