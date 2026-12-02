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
    virtual ~Notifier() = default;
    virtual void notify(const Notification &notification) = 0;
};
