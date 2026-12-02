#include "ui/backend.h"

#include "app/reportservice.h"
#include "infra/paths.h"
#include "runtime.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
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
    m_account = m_runtime.provider().accounts().accounts().active();
    refreshIntegration();
    loadLimits();
    refresh();
}

QVariantList Backend::accounts() const {
    const Accounts a = m_runtime.provider().accounts().accounts();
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
    const auto all = m_runtime.provider().accounts().accounts().all();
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
        runtime.sync().refresh([self](qint64 done, qint64 total) {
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
        Budgets budgets;
        if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok())
            return {{"error", loaded.error}};
        return runtime.reports().build(budgets, {account}).toJson();
    }));
    refreshIntegration();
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
        bool active = false;
        bool budgeted = false;
        for (const auto &declared : report.value("windows").toArray()) {
            const QJsonObject usage = p.value(declared.toObject().value("id").toString()).toObject();
            if (declared.toObject().value("primary").toBool())
                active = usage.value("tokens").toObject().value("total").toDouble() > 0;
            // The default budget holds every project: it lists none of them.
            budgeted =
                budgeted || (!usage.value("budget").isNull() && usage.value("budgetKind").toString() != "default");
        }
        if (active || budgeted)
            projects.append(p.toVariantMap());
    }
    m_projects = projects;
    // Each window's own record, with what the provider says it is.
    QVariantList windows;
    for (const auto &value : report.value("windows").toArray()) {
        const QJsonObject declared = value.toObject();
        QJsonObject window = report.value(declared.value("id").toString()).toObject();
        for (auto it = declared.begin(); it != declared.end(); ++it)
            window.insert(it.key(), it.value());
        windows.append(window.toVariantMap());
    }
    m_windows = windows;
    loadLimits();
    m_loaded = true;
    emit reportChanged();
}

void Backend::setProblem(const QString &problem) {
    if (problem == m_problem)
        return;
    m_problem = problem;
    emit problemChanged();
}

QVariantMap Backend::provider() const {
    const ProviderInfo &info = m_runtime.info();
    return {{"id", info.id}, {"name", info.name}, {"planName", info.planName}};
}

void Backend::refreshIntegration() {
    const QVariantMap integration = m_runtime.provider().integration().status().toJson().toVariantMap();
    if (integration != m_integration) {
        m_integration = integration;
        emit integrationChanged();
    }
}

bool Backend::finish(const BudgetEdit &edit) {
    if (!edit.ok()) {
        setProblem(edit.error);
        return false;
    }
    if (!edit.changed)
        return true;
    m_history.record(edit.before);
    emit historyChanged();
    loadLimits();
    refresh();
    return true;
}

bool Backend::setBudget(const QString &project, const QVariantMap &shares) {
    // The editor shows the windows it changes; the project's shares in any
    // other window (another provider's) are left as they are.
    QMap<QString, double> changed;
    for (auto it = shares.begin(); it != shares.end(); ++it) {
        const double share = it.value().toDouble();
        changed.insert(it.key(), share > 0 ? share : -1);
    }
    return finish(m_runtime.budgets().changeShares(project, changed));
}

void Backend::loadLimits() {
    Budgets budgets;
    if (!m_runtime.budgets().load(budgets).ok())
        return;
    const auto shares = [](const Budget &budget) {
        QVariantMap map;
        for (auto it = budget.shares.begin(); it != budget.shares.end(); ++it)
            map.insert(it.key(), it.value());
        return map;
    };
    QStringList users = budgets.reserveUsers();
    users.sort();
    const QVariantMap limits{
        {"default", shares(budgets.defaultBudget())}, {"reserve", shares(budgets.reserve())}, {"reserveUsers", users}};
    if (limits != m_limits) {
        m_limits = limits;
        emit limitsChanged();
    }
}

bool Backend::setLimits(const QVariantMap &defaultShares, const QVariantMap &reserveShares) {
    const auto changes = [](const QVariantMap &shares) {
        QMap<QString, double> changed;
        for (auto it = shares.begin(); it != shares.end(); ++it) {
            const double share = it.value().toDouble();
            changed.insert(it.key(), share > 0 ? share : -1);
        }
        return changed;
    };
    return finish(m_runtime.budgets().changeLimits(changes(defaultShares), changes(reserveShares)));
}

bool Backend::setReserveUser(const QString &project, bool allowed) {
    return finish(m_runtime.budgets().setReserveUser(project, allowed));
}

QString Backend::projectFolder(const QString &text) {
    QString path = text.trimmed();
    if (path.startsWith("file://"))
        path = QUrl(path).toLocalFile();
    if (path == "~" || path.startsWith("~/"))
        path = QDir::homePath() + path.mid(1);
    if (path.isEmpty())
        return {};
    const QFileInfo info(path);
    if (!info.isDir()) {
        emit message(tr("%1 isn't a folder.").arg(path));
        return {};
    }
    return m_runtime.provider().projects().canonical(info.absoluteFilePath());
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
    if (!m_history.canUndo())
        return;
    const BudgetEdit edit = m_history.undo();
    if (!edit.ok())
        setProblem(edit.error);
    emit historyChanged();
    loadLimits();
    refresh();
}

void Backend::redo() {
    if (!m_history.canRedo())
        return;
    const BudgetEdit edit = m_history.redo();
    if (!edit.ok())
        setProblem(edit.error);
    emit historyChanged();
    loadLimits();
    refresh();
}

void Backend::connectAgent() {
    const SetupResult result =
        m_runtime.provider().integration().connect({QCoreApplication::applicationFilePath(), false});
    if (!result.ok())
        setProblem(result.error);
    else
        emit message(tr("Connected to %1. New sessions get the budget hook, status line, and MCP server.")
                         .arg(m_runtime.info().name));
    refreshIntegration();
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
