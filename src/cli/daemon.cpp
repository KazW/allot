#include "cli/daemon.h"

#include "domain/budgets.h"
#include "runtime.h"
#include "qtstd.h"

#include <QCoreApplication>
#include <QTextStream>
#include <QTimer>
#include <utility>

// Test hooks for the sanitizer soak (tests/soak/daemon.sh): ALLOT_TICK_MS
// ticks faster, ALLOT_TICK_LIMIT exits after that many ticks. Both are unset
// in every real run.
Daemon::Daemon(QObject *parent) : QObject(parent), m_limit(qEnvironmentVariableIntValue("ALLOT_TICK_LIMIT")) {
    const int everyMs = qEnvironmentVariableIntValue("ALLOT_TICK_MS");
    m_timer.setInterval(everyMs > 0 ? everyMs : 30000);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
}

void Daemon::start() {
    // Queued, so the first tick runs once the event loop is: a limit of 1 quits
    // from it, and quit() before exec() is ignored.
    m_timer.start();
    QTimer::singleShot(0, this, [this] { tick(); });
}

void Daemon::tick() {
    // Waiting for the hub runs the event loop, so a slow one lets the timer
    // fire again: that pass is skipped rather than run inside this one.
    if (m_running)
        return;
    m_running = true;
    runOnce();
    m_running = false;
    if (m_limit > 0 && ++m_ticks >= m_limit) {
        m_timer.stop();
        QTextStream(stderr) << "allot daemon: " << m_ticks << " ticks" << Qt::endl;
        QCoreApplication::quit();
    }
}

// Each provider is synced on a runtime of its own, in turn, so one that
// fails doesn't hold the others back.
void Daemon::runOnce() {
    const QStringList ids = Runtime::usageIds();
    for (const QString &id : ids)
        runProvider(id, m_omarchyModified[id]);
    m_first = false;
    warmFleet();
}

// Reads the whole fleet from the hub, when this machine has one, into the
// answers kept for the window and the commands. Logged like a push: a failure
// when it starts or changes. A connection that can't be read is the push's to
// report.
void Daemon::warmFleet() {
    Runtime runtime(Runtime::defaultProviderId());
    QString unreadable;
    FleetViewService *fleet = runtime.fleet(&unreadable);
    if (!fleet)
        return;
    QString problem = toQt(fleet->warm().error);
    if (problem != m_warmError && !problem.isEmpty())
        QTextStream(stderr) << "allot daemon: fleet: " << problem << Qt::endl;
    m_warmError = std::move(problem);
}

// Pushes what is new to the hub, when this machine has one. A failure is
// logged when it starts or changes, not on every tick the hub stays down.
void Daemon::pushToHub(const QString &id, Runtime &runtime) {
    QString problem;
    const std::optional<PushService::Report> report = runtime.pushToHub(&problem);
    if (report && !report->error.empty())
        problem = toQt(report->error);
    QString &last = m_pushErrors[id];
    if (problem != last && !problem.isEmpty())
        QTextStream(stderr) << "allot daemon: hub: " << problem << Qt::endl;
    last = std::move(problem);
}

void Daemon::runProvider(const QString &id, std::int64_t &omarchyModified) {
    Runtime runtime(id);
    if (!runtime.open(m_first)) {
        QTextStream(stderr) << "allot daemon: " << runtime.error() << Qt::endl;
        return;
    }
    if (runtime.tokenOnly()) {
        const auto scan = runtime.scanTokens();
        if (scan.failed || scan.unread > 0)
            QTextStream(stderr) << "allot daemon: could not scan the usage ledger" << Qt::endl;
        pushToHub(id, runtime);
        return;
    }
    runtime.sync().pollPlan();
    runtime.sync().scan();
    runtime.sync().importReadingsChangedSince(omarchyModified);
    pushToHub(id, runtime);

    Budgets budgets;
    if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok()) {
        QTextStream(stderr) << "allot daemon: " << toQt(loaded.error) << Qt::endl;
        return;
    }
    runtime.alerts().notifyBudgets(budgets);
}
