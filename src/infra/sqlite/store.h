#pragma once

#include <QSqlDatabase>
#include <QString>

// One SQLite connection to allot's database. The window, the daemon, the
// hook, and the status line all open it at once, so it runs in WAL mode with
// a busy timeout, and every Store gets its own named connection (Qt's SQL
// connections can't be shared across threads).
class Store {
  public:
    explicit Store(const QString &path = {});
    ~Store();
    Store(const Store &) = delete;
    Store &operator=(const Store &) = delete;
    Store(Store &&) = delete;
    Store &operator=(Store &&) = delete;

    [[nodiscard]] bool ok() const { return m_error.isEmpty(); }
    [[nodiscard]] QString error() const { return m_error; }
    QSqlDatabase &db() { return m_db; }

    [[nodiscard]] QString meta(const QString &key) const;
    void setMeta(const QString &key, const QString &value);

  private:
    bool migrate();

    QString m_name;
    QString m_error;
    QSqlDatabase m_db;
};
