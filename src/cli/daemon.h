#pragma once

#include <QObject>
#include <QTimer>

// `allot daemon`: the systemd user service. Every 30 seconds it reads what
// the transcripts gained, takes in the plan readings Omarchy's Agents panel
// fetched, refits the calibration, and notifies when a project nears (80%)
// or reaches its budget, once per window.
class Daemon : public QObject {
    Q_OBJECT
  public:
    explicit Daemon(QObject *parent = nullptr);
    void start();

  private:
    void tick();

    QTimer m_timer;
    qint64 m_omarchyModified = 0;
};
