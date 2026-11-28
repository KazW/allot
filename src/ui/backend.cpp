#include "ui/backend.h"

#include "app/reportservice.h"
#include "infra/claude/accounts.h"
#include "infra/claude/readings.h"
#include "infra/claude/scanner.h"
#include "infra/claude/setup.h"
#include "infra/paths.h"
#include "infra/config/budgetfile.h"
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
    m_account = Accounts::load().active();
    refreshClaude();
    refresh();
}

QVariantList Backend::accounts() const {
    const Accounts a = Accounts::load();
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
    const auto all = Accounts::load().all();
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
        if (const Outcome loaded = runtime.budgetStore().load(budgets); !loaded.ok())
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

bool Backend::change(const std::function<bool(Budgets &, QString &)> &edit) {
    BudgetFile file;
    Budgets budgets;
    QString error;
    if (const Outcome loaded = file.load(budgets); !loaded.ok()) {
        setProblem(loaded.error);
        return false;
    }
    const QJsonObject before = budgets.toJson();
    if (!edit(budgets, error)) {
        setProblem(error);
        return false;
    }
    if (budgets.toJson() == before)
        return true;
    if (const Outcome saved = file.save(budgets); !saved.ok()) {
        setProblem(saved.error);
        return false;
    }
    m_undo.append(before);
    m_redo.clear();
    emit historyChanged();
    refresh();
    return true;
}

bool Backend::setBudget(const QString &project, double weekly, double session, double fable) {
    return change([&](Budgets &b, QString &) {
        b.set(project, {weekly > 0 ? weekly : -1, session > 0 ? session : -1, fable > 0 ? fable : -1});
        return true;
    });
}

bool Backend::clearBudget(const QString &project) {
    return change([&](Budgets &b, QString &) {
        b.clear(project);
        return true;
    });
}

bool Backend::rename(const QString &project, const QString &name) {
    return change([&](Budgets &b, QString &) {
        b.setName(project, name);
        return true;
    });
}

bool Backend::merge(const QString &from, const QString &into) {
    bool both = false;
    const bool ok = change([&](Budgets &b, QString &error) {
        both = b.get(from).isSet() && b.effective(into).isSet();
        return b.merge(from, into, &error);
    });
    if (ok && both)
        emit message(
            tr("Both projects had budgets: the target's applies, and the other's comes back if you split them."));
    return ok;
}

bool Backend::unmerge(const QString &from) {
    return change([&](Budgets &b, QString &) {
        b.unmerge(from);
        return true;
    });
}

void Backend::undo() {
    if (m_undo.isEmpty())
        return;
    BudgetFile file;
    Budgets budgets;
    file.load(budgets);
    m_redo.append(budgets.toJson());
    budgets.fromJson(m_undo.takeLast());
    if (const Outcome saved = file.save(budgets); !saved.ok())
        setProblem(saved.error);
    emit historyChanged();
    refresh();
}

void Backend::redo() {
    if (m_redo.isEmpty())
        return;
    BudgetFile file;
    Budgets budgets;
    file.load(budgets);
    m_undo.append(budgets.toJson());
    budgets.fromJson(m_redo.takeLast());
    if (const Outcome saved = file.save(budgets); !saved.ok())
        setProblem(saved.error);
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
