#pragma once

#include "domain/fit_cache.h"
#include "domain/notification_log.h"
#include "domain/outcome.h"
#include "domain/project_key_store.h"
#include "domain/push_outbox.h"
#include "domain/scan_ledger.h"
#include "domain/usage_store.h"

#include <QSqlDatabase>
#include <QString>
#include <cstdint>
#include <optional>
#include <set>

// One SQLite connection to allot's database. The window, the daemon, the
// hook, and the status line all open it at once, so it runs in WAL mode with
// a busy timeout, and every store gets its own named connection (Qt's SQL
// connections can't be shared across threads). It implements every port that
// keeps its state in the database.
class SqliteStore : public UsageStore,
                    public FitCache,
                    public NotificationLog,
                    public ScanLedger,
                    public ProjectKeyStore,
                    public PushOutbox {
  public:
    explicit SqliteStore(const QString &path = {});
    ~SqliteStore() override;
    SqliteStore(const SqliteStore &) = delete;
    SqliteStore &operator=(const SqliteStore &) = delete;
    SqliteStore(SqliteStore &&) = delete;
    SqliteStore &operator=(SqliteStore &&) = delete;

    [[nodiscard]] bool ok() const { return m_error.isEmpty(); }
    [[nodiscard]] const QString &error() const { return m_error; }
    QSqlDatabase &db() { return m_db; }

    [[nodiscard]] std::vector<Message> messages(const std::string &provider, std::int64_t since) const override;
    [[nodiscard]] std::vector<Message> messagesOf(const std::string &provider,
                                                  const std::set<std::string> &projects) const override;
    [[nodiscard]] std::vector<ProjectTotal> projectTotals(const std::string &provider) const override;
    [[nodiscard]] std::int64_t lastMessageAt(const std::string &provider, const std::string &session) const override;
    [[nodiscard]] std::int64_t firstMessageAt(const std::string &provider) const override;
    [[nodiscard]] std::vector<Reading> readings(const ReadingQuery &query) const override;
    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series) const override;
    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string &provider) const override;

    // How sessions are read back: as they were stored (a machine's own), or
    // each behind the machine that pushed it, so that one machine's session is
    // never another's even when both name it alike (a hub's: see SqliteHub).
    enum class Sessions : std::uint8_t { AsStored, ByMachine };
    [[nodiscard]] std::vector<Message> messages(const std::string &provider, std::int64_t since,
                                                Sessions sessions) const;
    [[nodiscard]] std::vector<Message> messagesOf(const std::string &provider, const std::set<std::string> &projects,
                                                  Sessions sessions) const;
    [[nodiscard]] std::int64_t lastMessageAt(const std::string &provider, const std::string &session,
                                             Sessions sessions) const;
    [[nodiscard]] std::vector<Reading> readings(const ReadingQuery &query, Sessions sessions) const;
    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series, Sessions sessions) const;
    // The SQL that reads a row's session that way, from the columns session
    // and machine behind `prefix` ("m." for a table named m). NULL stays NULL.
    [[nodiscard]] static QString sessionSql(Sessions sessions, const QString &prefix = {});

    [[nodiscard]] std::vector<SeatChange> seatChanges(const std::string &provider) const override;
    bool insertReading(const Reading &reading) override;
    bool writeReading(const Reading &reading, bool *failed);
    void recordSession(const SessionAccount &session) override;
    [[nodiscard]] bool observeSeat(const std::string &provider, const SeatObserver &observer) override;

    [[nodiscard]] CachedFit load(const std::string &provider, const std::string &account,
                                 const std::string &window) const override;
    void save(const std::string &provider, const std::string &account, const std::string &window,
              const CachedFit &cached) override;
    [[nodiscard]] WindowShares loadShares(const std::string &provider, const std::string &account,
                                          const std::string &window) const override;
    WindowShares saveShares(const std::string &provider, const std::string &account, const std::string &window,
                            const WindowShares &shares, double reading = -1) override;

    [[nodiscard]] bool clearShares(const std::string &provider) override;
    bool firstTime(const Alert &alert) override;
    [[nodiscard]] std::int64_t shareGeneration(const QString &provider) const;
    // Drops the provider's shares and starts a new generation; the caller holds the transaction.
    [[nodiscard]] bool dropShares(const QString &provider);

    [[nodiscard]] std::int64_t offset(const std::string &path) const override;
    [[nodiscard]] std::map<std::string, std::int64_t> offsets() const override;
    [[nodiscard]] std::map<std::string, std::string> projectFolders(const std::string &provider) const override;
    int commit(const ScanBatch &batch) override;

    [[nodiscard]] std::map<std::string, std::string> projectKeys() const override;
    [[nodiscard]] std::vector<std::string> unkeyedProjects() const override;
    [[nodiscard]] bool addProjectKeys(const std::map<std::string, std::string> &keys) override;
    [[nodiscard]] bool projectKeysRepaired() const override;
    [[nodiscard]] bool repairProjectKeys(const std::map<std::string, std::string> &keys) override;

    [[nodiscard]] Outgoing pending(const std::string &provider, const PushCursor &after, int limit) const override;
    [[nodiscard]] PushCursor pushCursor(const std::string &provider) const override;
    [[nodiscard]] bool setPushCursor(const std::string &provider, const PushCursor &cursor) override;

    // A setting that can change while allot runs (the budgets document, say);
    // none when it was never stored or can't be read.
    [[nodiscard]] std::optional<QString> setting(const QString &key) const;
    // The same, telling a setting never stored (ok, and none) from one that
    // can't be read (a failure).
    [[nodiscard]] Outcome readSetting(const QString &key, std::optional<QString> &value) const;
    // Stores a setting whole, replacing what it was; false when it can't.
    [[nodiscard]] bool setSetting(const QString &key, const QString &value);

  private:
    bool migrate();
    bool upgrade(QSqlQuery &q);
    [[nodiscard]] QString meta(const QString &key) const;
    void setMeta(const QString &key, const QString &value);
    // Has every provider's messages under a path pushed (again): see PushCursor. The caller holds the transaction.
    [[nodiscard]] bool pushAgain(const QString &path);

    QString m_name;
    QString m_error;
    QSqlDatabase m_db;
};
