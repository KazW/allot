#include "cli/daemon.h"

#include "domain/budgets.h"
#include "runtime.h"

#include <QTextStream>

Daemon::Daemon(QObject *parent) : QObject(parent) {
    m_timer.setInterval(30000);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
}

void Daemon::start() {
    tick();
    m_timer.start();
}

void Daemon::tick() {
    Runtime runtime;
    if (!runtime.open()) {
        QTextStream(stderr) << "allot daemon: " << runtime.error() << Qt::endl;
        return;
    }
    runtime.sync().scan();
    runtime.sync().importReadingsChangedSince(m_omarchyModified);

    Budgets budgets;
    if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok()) {
        QTextStream(stderr) << "allot daemon: " << loaded.error << Qt::endl;
        return;
    }
    runtime.alerts().notifyBudgets(budgets);
}
