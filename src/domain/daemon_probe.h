#pragma once

// Whether the daemon is running, which decides if the database may be replaced.
class DaemonProbe {
  public:
    DaemonProbe() = default;
    DaemonProbe(const DaemonProbe &) = delete;
    DaemonProbe &operator=(const DaemonProbe &) = delete;
    DaemonProbe(DaemonProbe &&) = delete;
    DaemonProbe &operator=(DaemonProbe &&) = delete;
    virtual ~DaemonProbe() = default;
    [[nodiscard]] virtual bool running() const = 0;
};
