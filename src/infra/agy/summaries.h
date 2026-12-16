#pragma once

#include "infra/agy/workspaces.h"

#include <QSqlDatabase>
#include <QString>

// agy's list of conversations (conversation_summaries.db), read for one thing:
// the workspace a conversation was started in, which is the project it is
// charged to. The database is live (WAL) and not a public interface, so it is
// opened read-only with a short busy timeout, and anything unexpected in it
// means "unknown, ask again next scan".
class AgySummaries : public AgyWorkspaces {
  public:
    explicit AgySummaries(const QString &path);
    ~AgySummaries() override;
    AgySummaries(const AgySummaries &) = delete;
    AgySummaries &operator=(const AgySummaries &) = delete;
    AgySummaries(AgySummaries &&) = delete;
    AgySummaries &operator=(AgySummaries &&) = delete;

    // For AgyScanner: opens the database at path.
    static Opener opener(const QString &path);

    [[nodiscard]] Project projectOf(const std::string &conversation) const override;

  private:
    struct Row {
        QString workspace;  // the first root, as a path
        QString parent;
    };
    [[nodiscard]] bool row(const QString &conversation, Row &found) const;

    QString m_name;
    QSqlDatabase m_db;
    bool m_open = false;
};
