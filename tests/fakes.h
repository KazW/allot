#pragma once

// Test doubles for the ports in src/domain/: each is the smallest working
// stand-in, so a service can be tested without files, a database or the clock.

#include "domain/clock.h"

// A clock that says whatever the test set it to.
class FakeClock : public Clock {
  public:
    explicit FakeClock(qint64 now = 0) : m_now(now) {}
    void set(qint64 now) { m_now = now; }
    [[nodiscard]] qint64 now() const override { return m_now; }

  private:
    qint64 m_now;
};

#include "domain/notifier.h"

#include <QVector>

// A notifier that keeps what it was asked to send.
class FakeNotifier : public Notifier {
  public:
    void notify(const Notification &notification) override { sent.append(notification); }
    QVector<Notification> sent;
};
