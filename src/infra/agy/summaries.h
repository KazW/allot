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

    struct Project {
        QString path;          // empty when there is no answer
        bool settled = false;  // the chain of parents ends at a root; false when it is broken
    };
    // The directory of the conversation's first workspace root. A subagent's
    // conversation is charged where its root conversation is (the chain of
    // parents, with a visited set and a depth bound). When the chain is
    // broken (a parent has no row yet, or the chain loops or is too deep) the
    // path is the conversation's own workspace and settled is false: the
    // parent's row may still turn up, so the caller can ask again.
    [[nodiscard]] Project projectOf(const QString &conversation) const;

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
