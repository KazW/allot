#include "ui/backend.h"

#include "app/reportservice.h"
#include "infra/claude/accounts.h"
#include "infra/claude/readings.h"
#include "infra/claude/scanner.h"
#include "infra/claude/setup.h"
#include "infra/paths.h"
#include "runtime.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QLocale>
#include <QMetaObject>
#include <QPointer>
#include <QtConcurrent>

Backend::Backend(QObject *parent) : QObject(parent) {
    connect(&m_watcher, &QFutureWatcher<QJsonObject>::finished, this, [this] {
        m_busy = false;
        emit busyChanged();
        apply(m_watcher.result());
        if (m_again) {
            m_again = false;
            refresh();
        }
    });
    m_timer.setInterval(20000);
    connect(&m_timer, &QTimer::timeout, this, &Backend::refresh);
    m_timer.start();
    m_account = m_runtime.accounts().accounts().active();
    refreshClaude();
    refresh();
}

QVariantList Backend::accounts() const {
    const Accounts a = m_runtime.accounts().accounts();
    QVariantList list;
    for (const auto &account : a.all()) {
        QVariantMap o = account.toJson().toVariantMap();
        o.insert("active", account.id == a.active());
        list.append(o);
    }
    return list;
}

void Backend::setAccount(const QString &account) {
    if (account == m_account)
        return;
    m_account = account;
    emit accountChanged();
    refresh();
}

void Backend::nextAccount() {
    const auto all = m_runtime.accounts().accounts().all();
    for (int i = 0; i < all.size(); ++i)
        if (all[i].id == m_account) {
            setAccount(all[(i + 1) % all.size()].id);
            return;
        }
    if (!all.isEmpty())
        setAccount(all.first().id);
}

void Backend::refresh() {
    if (m_busy) {
        m_again = true;
        return;
    }
    m_busy = true;
    m_progress = 0;
    emit busyChanged();
    const QPointer<Backend> self(this);
    const QString account = m_account;
    // The first run reads every transcript (gigabytes on a busy machine), so
    // it happens on a worker thread with its own database connection and
    // reports progress back.
    m_watcher.setFuture(QtConcurrent::run([self, account]() -> QJsonObject {
        Runtime runtime;
        if (!runtime.open())
            return {{"error", runtime.error()}};
        runtime.sync().scan([self](qint64 done, qint64 total) {
            QMetaObject::invokeMethod(
                self.data(),
                [self, done, total] {
                    Backend *backend = self.data();
                    if (backend && total > 0) {
                        backend->m_progress = static_cast<double>(done) / static_cast<double>(total);
                        emit backend->busyChanged();
                    }
                },
                Qt::QueuedConnection);
        });
        runtime.sync().importReadings();
        Budgets budgets;
        if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok())
            return {{"error", loaded.error}};
        return runtime.reports().build(budgets, {account}).toJson();
    }));
    refreshClaude();
}

void Backend::apply(const QJsonObject &report) {
    if (report.contains("error")) {
        setProblem(report.value("error").toString());
        return;
    }
    setProblem({});
    QVariantList projects;
    // Projects that did nothing this week and have no budget stay out of the
    // list; they'd only push the active ones down.
    for (const auto &value : report.value("projects").toArray()) {
        const QJsonObject p = value.toObject();
        const bool active = p.value("weekly").toObject().value("tokens").toObject().value("total").toDouble() > 0;
        bool budgeted = false;
        for (const char *window : {"weekly", "session", "fable"})
            budgeted = budgeted || !p.value(QLatin1String(window)).toObject().value("budget").isNull();
        if (active || budgeted)
            projects.append(p.toVariantMap());
    }
    m_projects = projects;
    m_weekly = report.value("weekly").toObject().toVariantMap();
    m_session = report.value("session").toObject().toVariantMap();
    m_fable = report.value("fable").toObject().toVariantMap();
    m_loaded = true;
    emit reportChanged();
}

void Backend::setProblem(const QString &problem) {
    if (problem == m_problem)
        return;
    m_problem = problem;
    emit problemChanged();
}

void Backend::refreshClaude() {
    const QVariantMap claude = ClaudeSetup::status().toJson().toVariantMap();
    if (claude != m_claude) {
        m_claude = claude;
        emit claudeChanged();
    }
}

bool Backend::finish(const BudgetEdit &edit) {
    if (!edit.ok()) {
        setProblem(edit.error);
        return false;
    }
    if (!edit.changed)
        return true;
    m_undo.append(edit.before);
    m_redo.clear();
    emit historyChanged();
    refresh();
    return true;
}

bool Backend::setBudget(const QString &project, double weekly, double session, double fable) {
    return finish(m_runtime.budgets().setBudget(
        project, {weekly > 0 ? weekly : -1, session > 0 ? session : -1, fable > 0 ? fable : -1}));
}

bool Backend::clearBudget(const QString &project) { return finish(m_runtime.budgets().clearBudget(project)); }

bool Backend::rename(const QString &project, const QString &name) {
    return finish(m_runtime.budgets().rename(project, name));
}

bool Backend::merge(const QString &from, const QString &into) {
    const MergeEdit merged = m_runtime.budgets().merge(from, into);
    const bool ok = finish(merged.edit);
    if (ok && merged.bothBudgeted)
        emit message(
            tr("Both projects had budgets: the target's applies, and the other's comes back if you split them."));
    return ok;
}

bool Backend::unmerge(const QString &from) { return finish(m_runtime.budgets().unmerge(from)); }

void Backend::undo() {
    if (m_undo.isEmpty())
        return;
    const BudgetEdit edit = m_runtime.budgets().restore(m_undo.takeLast());
    m_redo.append(edit.before);
    if (!edit.ok())
        setProblem(edit.error);
    emit historyChanged();
    refresh();
}

void Backend::redo() {
    if (m_redo.isEmpty())
        return;
    const BudgetEdit edit = m_runtime.budgets().restore(m_redo.takeLast());
    m_undo.append(edit.before);
    if (!edit.ok())
        setProblem(edit.error);
    emit historyChanged();
    refresh();
}

void Backend::connectClaude() {
    QString error;
    QStringList done;
    if (!ClaudeSetup::setup(QCoreApplication::applicationFilePath(), false, &error, &done))
        setProblem(error);
    else
        emit message(tr("Connected to Claude Code. New sessions get the budget hook, status line, and MCP server."));
    refreshClaude();
}

// The window formats with the language's separators; the CLI stays in the
// C locale so scripts can parse it.
QString Backend::tokens(double count) const {
    const QLocale locale;
    for (const auto &[size, suffix] : {std::pair<double, const char *>{1e9, "B"}, {1e6, "M"}, {1e3, "K"}})
        if (count >= size)
            return locale.toString(count / size, 'f', size == 1e3 ? 0 : 1) + QLatin1String(suffix);
    return locale.toString(static_cast<qint64>(count));
}
