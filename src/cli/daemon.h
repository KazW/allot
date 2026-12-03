#pragma once

#include <QHash>
#include <QObject>
#include <QTimer>
#include <cstdint>

// `allot daemon`: the systemd user service. Every 30 seconds, for each
// provider, it reads what the transcripts gained, takes in the plan readings Omarchy's Agents panel
// fetched, refits the calibration, and notifies when a project nears (80%)
// or reaches its budget, once per window.
class Daemon : public QObject {
    Q_OBJECT
  public:
    explicit Daemon(QObject *parent = nullptr);
    void start();

  private:
    void tick();
    void runOnce();
    void runProvider(const QString &id, std::int64_t &omarchyModified);

    QTimer m_timer;
    int m_limit;  // ALLOT_TICK_LIMIT: stop after this many ticks (0: never)
    int m_ticks = 0;
    QHash<QString, std::int64_t> m_omarchyModified;  // by provider id
};
