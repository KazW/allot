#pragma once

#include <QSqlDatabase>
#include <QString>

// agy's list of conversations (conversation_summaries.db), read for one thing:
// the workspace a conversation was started in, which is the project it is
// charged to. The database is live (WAL) and not a public interface, so it is
// opened read-only with a short busy timeout, and anything unexpected in it
// means "unknown, ask again next scan".
class AgySummaries {
  public:
    explicit AgySummaries(const QString &path);
    ~AgySummaries();
    AgySummaries(const AgySummaries &) = delete;
    AgySummaries &operator=(const AgySummaries &) = delete;
    AgySummaries(AgySummaries &&) = delete;
    AgySummaries &operator=(AgySummaries &&) = delete;

    // The directory of the conversation's first workspace root. A subagent's
    // conversation is charged where its root conversation is (the chain of
    // parents, with a visited set and a depth bound); when the chain is broken
    // it falls back to its own workspace. Empty when there is no answer.
    [[nodiscard]] QString projectOf(const QString &conversation) const;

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
