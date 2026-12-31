#pragma once

#include <QHash>
#include <QObject>
#include <QTimer>
#include <cstdint>

class Runtime;

// `allot daemon`: the systemd user service. Every 30 seconds, for each
// provider, it reads what the transcripts gained, takes in the plan readings Omarchy's Agents panel
// fetched, refits the calibration, and notifies when a project nears (80%)
// or reaches its budget, once per window. With a hub connected (allot hub
// connect), it pushes what it recorded there, then reads the fleet back, so
// the window and the bar find it at hand.
class Daemon : public QObject {
    Q_OBJECT
  public:
    explicit Daemon(QObject *parent = nullptr);
    void start();

  private:
    void tick();
    void runOnce();
    void runProvider(const QString &id, std::int64_t &omarchyModified);
    void pushToHub(const QString &id, Runtime &runtime);
    void warmFleet();

    QTimer m_timer;
    int m_limit;  // ALLOT_TICK_LIMIT: stop after this many ticks (0: never)
    int m_ticks = 0;
    bool m_running = false;                          // a pass is under way
    bool m_first = true;                             // the first pass goes over the project keys again
    QHash<QString, std::int64_t> m_omarchyModified;  // by provider id
    QHash<QString, QString> m_pushErrors;            // the last push failure, by provider id
    QString m_warmError;                             // the last failure to read the fleet
};
