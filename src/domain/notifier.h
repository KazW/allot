#pragma once

#include <string>

struct Notification {
    std::string title;
    std::string body;
    bool critical = false;
};

// Tells the person something, on the desktop or wherever they will see it.
class Notifier {
  public:
    Notifier() = default;
    Notifier(const Notifier &) = delete;
    Notifier &operator=(const Notifier &) = delete;
    Notifier(Notifier &&) = delete;
    Notifier &operator=(Notifier &&) = delete;
    virtual ~Notifier() = default;
    virtual void notify(const Notification &notification) = 0;
};
