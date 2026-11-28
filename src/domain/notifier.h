#pragma once

#include <QString>

struct Notification {
    QString title;
    QString body;
    bool critical = false;
};

// Tells the person something, on the desktop or wherever they will see it.
class Notifier {
  public:
    virtual ~Notifier() = default;
    virtual void notify(const Notification &notification) = 0;
};
