#include "cli/daemon.h"

#include "domain/budgets.h"
#include "runtime.h"
#include "qtstd.h"

#include <QCoreApplication>
#include <QTextStream>
#include <QTimer>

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
    runOnce();
    if (m_limit > 0 && ++m_ticks >= m_limit) {
        m_timer.stop();
        QTextStream(stderr) << "allot daemon: " << m_ticks << " ticks" << Qt::endl;
        QCoreApplication::quit();
    }
}

void Daemon::runOnce() {
    Runtime runtime;
    if (!runtime.open()) {
        QTextStream(stderr) << "allot daemon: " << runtime.error() << Qt::endl;
        return;
    }
    runtime.sync().scan();
    runtime.sync().importReadingsChangedSince(m_omarchyModified);

    Budgets budgets;
    if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok()) {
        QTextStream(stderr) << "allot daemon: " << toQt(loaded.error) << Qt::endl;
        return;
    }
    runtime.alerts().notifyBudgets(budgets);
}
