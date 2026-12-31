#pragma once

#include "app/budgethistory.h"
#include "runtime.h"

#include <QFutureWatcher>
#include <QJsonObject>
#include <QObject>
#include <cstdint>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QStringList>
#include <memory>

// The window's state: the same report `allot status --all --json` prints,
// rebuilt off the UI thread every 20 seconds, plus budget, name and merge editing with undo.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList projects READ projects NOTIFY reportChanged)
    Q_PROPERTY(QVariantList windows READ windows NOTIFY reportChanged)
    Q_PROPERTY(QVariantMap provider READ provider NOTIFY providerChanged)
    Q_PROPERTY(QVariantList providers READ providers CONSTANT)
    Q_PROPERTY(bool loaded READ loaded NOTIFY reportChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(double progress READ progress NOTIFY busyChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    Q_PROPERTY(QVariantMap integration READ integration NOTIFY integrationChanged)
    Q_PROPERTY(QString setupParts READ setupParts NOTIFY integrationChanged)
    Q_PROPERTY(QString setupMissing READ setupMissing NOTIFY integrationChanged)
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountChanged)
    Q_PROPERTY(QString account READ account WRITE setAccount NOTIFY accountChanged)
    Q_PROPERTY(QVariantMap limits READ limits NOTIFY limitsChanged)
    Q_PROPERTY(QString screenshotOpen READ screenshotOpen CONSTANT)
    Q_PROPERTY(int week READ week NOTIFY weekChanged)
    Q_PROPERTY(QVariantMap weekInfo READ weekInfo NOTIFY reportChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    Q_PROPERTY(bool hubConfigured READ hubConfigured CONSTANT)
    Q_PROPERTY(QString scope READ scope WRITE setScope NOTIFY scopeChanged)
    Q_PROPERTY(bool fleetStale READ fleetStale NOTIFY fleetChanged)
    Q_PROPERTY(QString fleetFetchedAt READ fleetFetchedAt NOTIFY fleetChanged)
    Q_PROPERTY(QString fleetProblem READ fleetProblem NOTIFY fleetChanged)
    Q_PROPERTY(QVariantList fleetMachines READ fleetMachines NOTIFY fleetChanged)

  public:
    // providerId names the provider the window shows; empty is the default one.
    explicit Backend(const QString &providerId = {}, QObject *parent = nullptr);
    // Waits for a read under way: once the application object goes, the answer it waits for
    // would never be delivered, and the process would never end.
    ~Backend() override { m_watcher.waitForFinished(); }
    Backend(const Backend &) = delete;
    Backend &operator=(const Backend &) = delete;
    Backend(Backend &&) = delete;
    Backend &operator=(Backend &&) = delete;

    QVariantList projects() const { return m_projects; }
    // The windows the provider declares, each with what the plan says of it now.
    QVariantList windows() const { return m_windows; }
    // Which provider this is: its id, name, and what to call its plan.
    QVariantMap provider() const;
    // Every provider on offer (id, name, plan name), the selected one included.
    QVariantList providers() const;
    // P and Shift+P: the next or previous provider, with its own windows, accounts and weeks.
    Q_INVOKABLE void stepProvider(int step);
    Q_INVOKABLE void selectProvider(const QString &id);
    bool loaded() const { return m_loaded; }
    bool busy() const { return m_busy; }
    double progress() const { return m_progress; }
    const QString &problem() const { return m_problem; }
    QVariantMap integration() const { return m_integration; }
    // What the provider's setup installs, and what of it is not yet, as lists in the language.
    const QString &setupParts() const { return m_setupParts; }
    const QString &setupMissing() const { return m_setupMissing; }
    QVariantList accounts() const;
    const QString &account() const { return m_account; }
    void setAccount(const QString &id);
    // Tab: the next account's report.
    Q_INVOKABLE void nextAccount();
    // Which week the window shows: 0 is the current one, -1 last week, and so on.
    int week() const { return m_week; }
    // A past week's span and whether it has readings; empty for the current one.
    QVariantMap weekInfo() const { return m_weekInfo; }
    // [ and ]: a week back, a week forward (never past the current one, or
    // before the first recorded usage).
    Q_INVOKABLE void earlierWeek();
    Q_INVOKABLE void laterWeek();
    // Whether this machine is connected to a hub (allot hub connect).
    bool hubConfigured() const { return m_hubConfigured; }
    // "local" (this machine's usage) or "fleet" (the hub's); always "local" without a hub.
    QString scope() const { return m_fleet ? QStringLiteral("fleet") : QStringLiteral("local"); }
    void setScope(const QString &wanted);
    // Whether the fleet shown is the hub's last answer rather than its answer now, when it was read, and why.
    bool fleetStale() const { return m_fleetStale; }
    const QString &fleetFetchedAt() const { return m_fleetFetchedAt; }
    const QString &fleetProblem() const { return m_fleetProblem; }
    // The machines that pushed to the hub: name and last push.
    QVariantList fleetMachines() const { return m_fleetMachines; }
    bool canUndo() const { return m_history->canUndo(); }
    bool canRedo() const { return m_history->canRedo(); }

    // The default budget, the reserve (each a map of window id to percent,
    // only the windows set) and the reserve users, as stored.
    QVariantMap limits() const { return m_limits; }
    // What `mise run sandbox:window --open` asks the window to show for a screenshot; empty otherwise.
    QString screenshotOpen() const { return qEnvironmentVariable("ALLOT_SCREENSHOT_OPEN"); }
    // Sets the default budget's and the reserve's shares of the windows given (a missing or
    // non-positive one removes that window's) in one undo step.
    Q_INVOKABLE bool setLimits(const QVariantMap &defaultShares, const QVariantMap &reserveShares);
    // Marks a folder as one that may use the reserve, or takes the mark away.
    Q_INVOKABLE bool setReserveUser(const QString &project, bool allowed);
    // The project path a folder the person typed or picked stands for ("~" and "file://" understood);
    // empty, with the reason in a message, when it isn't a folder.
    Q_INVOKABLE QString projectFolder(const QString &text);

    // Reads what is shown again, a fleet from the hub itself.
    Q_INVOKABLE void refresh() { read(FleetReadPolicy::ForceLive); }
    // The language changed: the part names the window shows are worded again.
    void retranslate() { refreshIntegration(); }
    // The share for each window id; a missing or non-positive one removes that window's budget.
    Q_INVOKABLE bool setBudget(const QString &project, const QVariantMap &shares);
    Q_INVOKABLE bool clearBudget(const QString &project);
    // An empty name goes back to the folder name.
    Q_INVOKABLE bool rename(const QString &project, const QString &name);
    // Count FROM under INTO from now on; unmerge splits it back out.
    Q_INVOKABLE bool merge(const QString &from, const QString &into);
    Q_INVOKABLE bool unmerge(const QString &from);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void connectAgent();
    Q_INVOKABLE QString tokens(double count) const;

  Q_SIGNALS:
    void reportChanged();
    void busyChanged();
    void problemChanged();
    void integrationChanged();
    void historyChanged();
    void limitsChanged();
    void accountChanged();
    void providerChanged();
    void weekChanged();
    void scopeChanged();
    void fleetChanged();
    void message(const QString &text);

  private:
    // Reads what is shown again on a worker thread. The policy is the fleet's: after a click, an
    // answer kept a moment ago will do. What is shown stays until the new report is in.
    void read(FleetReadPolicy policy);
    // Shows the last answer kept from the hub connected now for the provider and account selected,
    // without waiting for the hub. Leaves what is shown alone when there is none.
    void showKeptFleet();
    void apply(const QJsonObject &report);
    // Drops what is shown, on the way to another provider or scope.
    void clearReport();
    // Takes the fleet's freshness, machines and accounts from a fleet report.
    void applyFleet(const QJsonObject &meta);
    // The fleet has no answer to show, not even a last one (the hub refuses, or it is another hub now):
    // what it said before goes. `listed` are the accounts it still lists.
    void dropFleet(const QJsonArray &listed);
    // Whether the fleet is shown, whose projects' budgets aren't this machine's to edit; says so.
    bool readOnly();
    // A past week, in the shape of the current report: one window (the
    // week's, with no reset to come) and the projects with their usage in it,
    // so the pie and bars draw it unchanged.
    void applyPast(const QJsonObject &past);
    // Takes a change to the budgets into the undo history and reloads; false when it was refused.
    bool finish(const BudgetEdit &edit);
    void setProblem(const QString &text);
    void refreshIntegration();
    // Called from the worker thread: moves the scan's progress to this one.
    static void postProgress(const QPointer<Backend> &self, std::int64_t done, std::int64_t total);
    void loadLimits();
    // Builds the runtime and undo history around one provider.
    void useProvider(const QString &providerId);

    QVariantList m_projects;
    QVariantList m_windows;
    QVariantMap m_integration;
    QString m_setupParts;
    QString m_setupMissing;
    QVariantMap m_limits;
    QVariantMap m_weekInfo;
    int m_week = 0;
    bool m_loaded = false, m_busy = false, m_again = false;
    bool m_againLive = false;  // the read to follow has to ask the hub
    double m_progress = 0;
    QString m_problem;
    QString m_account;
    QString m_wanted;     // the account to ask the fleet for: a kept answer may lack it and show another
    int m_selection = 0;  // counts switches of provider, scope and account
    int m_requested = 0;  // the switch count the report in flight was asked under
    QStringList m_providers;
    bool m_hubConfigured = false;
    bool m_fleet = false;  // the fleet is shown, not this machine
    bool m_fleetStale = false;
    QString m_fleetFetchedAt;
    QString m_fleetProblem;
    QVariantList m_fleetMachines;
    QStringList m_fleetAccounts;
    std::unique_ptr<Runtime>
        m_runtime;  // the provider shown, and the budgets file; the report is built on a runtime of its own
    std::unique_ptr<BudgetHistory> m_history;  // starts over with each provider
    QFutureWatcher<QJsonObject> m_watcher;
    QTimer m_timer;
};
