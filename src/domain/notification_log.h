#pragma once

#include <cstdint>
#include <string>

// One budget alert: a project reached a level in a window's current run.
struct Alert {
    std::string project;  // "<account>:<path>"
    std::string window;
    std::int64_t resetsAt = 0;  // the window's reset, so the next run alerts again
    int level = 0;              // 1 near, 2 over
    std::string provider;
};

// Remembers which alerts went out, so each is sent once per window.
class NotificationLog {
  public:
    NotificationLog() = default;
    NotificationLog(const NotificationLog &) = delete;
    NotificationLog &operator=(const NotificationLog &) = delete;
    NotificationLog(NotificationLog &&) = delete;
    NotificationLog &operator=(NotificationLog &&) = delete;
    virtual ~NotificationLog() = default;
    // Marks the alert as sent. True when it hadn't been before.
    [[nodiscard]] virtual bool firstTime(const Alert &alert) = 0;
};
