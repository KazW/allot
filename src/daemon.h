#pragma once

#include <QObject>
#include <QTimer>

#include <functional>

// `allot daemon`: the systemd user service. Every 30 seconds it reads what
// the transcripts gained, takes in the plan readings Omarchy's Agents panel
// fetched, refits the calibration, and notifies when a project nears (80%)
// or reaches its budget, once per window.
class Daemon : public QObject {
    Q_OBJECT
  public:
    explicit Daemon(QObject *parent = nullptr);
    void start();
    // One pass; public so the tests can run it without the timer.
    // `now` (ms since epoch) is 0 for the clock; tests pass their own.
    void tick(qint64 now = 0);
    // Replaces notify-send, so tests can count what would have been sent.
    using Notifier = std::function<void(const QString &title, const QString &body, bool critical)>;
    void setNotifier(Notifier notifier);

  private:
    QTimer m_timer;
    qint64 m_omarchyModified = 0;
    Notifier m_notifier;
};
