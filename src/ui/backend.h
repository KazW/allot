#pragma once

#include "app/budgethistory.h"
#include "runtime.h"

#include <QFutureWatcher>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

// The window's state: the same report `allot status --all --json` prints,
// rebuilt off the UI thread every 20 seconds, plus budget, name and merge editing with undo.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList projects READ projects NOTIFY reportChanged)
    Q_PROPERTY(QVariantMap weekly READ weekly NOTIFY reportChanged)
    Q_PROPERTY(QVariantMap session READ session NOTIFY reportChanged)
    Q_PROPERTY(QVariantMap fable READ fable NOTIFY reportChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY reportChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(double progress READ progress NOTIFY busyChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    Q_PROPERTY(QVariantMap claude READ claude NOTIFY claudeChanged)
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountChanged)
    Q_PROPERTY(QString account READ account WRITE setAccount NOTIFY accountChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)

  public:
    explicit Backend(QObject *parent = nullptr);

    QVariantList projects() const { return m_projects; }
    QVariantMap weekly() const { return m_weekly; }
    QVariantMap session() const { return m_session; }
    QVariantMap fable() const { return m_fable; }
    bool loaded() const { return m_loaded; }
    bool busy() const { return m_busy; }
    double progress() const { return m_progress; }
    QString problem() const { return m_problem; }
    QVariantMap claude() const { return m_claude; }
    QVariantList accounts() const;
    QString account() const { return m_account; }
    void setAccount(const QString &account);
    // Tab: the next account's report.
    Q_INVOKABLE void nextAccount();
    bool canUndo() const { return !m_history.canUndo(); }
    bool canRedo() const { return !m_history.canRedo(); }

    Q_INVOKABLE void refresh();
    // A negative value removes that window's budget.
    Q_INVOKABLE bool setBudget(const QString &project, double weekly, double session, double fable);
    Q_INVOKABLE bool clearBudget(const QString &project);
    // An empty name goes back to the folder name.
    Q_INVOKABLE bool rename(const QString &project, const QString &name);
    // Count FROM under INTO from now on; unmerge splits it back out.
    Q_INVOKABLE bool merge(const QString &from, const QString &into);
    Q_INVOKABLE bool unmerge(const QString &from);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void connectClaude();
    Q_INVOKABLE QString tokens(double count) const;

  signals:
    void reportChanged();
    void busyChanged();
    void problemChanged();
    void claudeChanged();
    void historyChanged();
    void accountChanged();
    void message(const QString &text);

  private:
    void apply(const QJsonObject &report);
    // Takes a change to the budgets into the undo history and reloads; false when it was refused.
    bool finish(const BudgetEdit &edit);
    void setProblem(const QString &problem);
    void refreshClaude();

    QVariantList m_projects;
    QVariantMap m_weekly, m_session, m_fable, m_claude;
    bool m_loaded = false, m_busy = false, m_again = false;
    double m_progress = 0;
    QString m_problem;
    QString m_account;
    Runtime m_runtime;  // for the budgets file; the report is built on a runtime of its own
    BudgetHistory m_history{m_runtime.budgets()};
    QFutureWatcher<QJsonObject> m_watcher;
    QTimer m_timer;
};
