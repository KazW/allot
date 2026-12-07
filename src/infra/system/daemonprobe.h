#pragma once

#include "domain/daemon_probe.h"

// Asks systemd's user manager whether allot.service is active.
class SystemdDaemonProbe : public DaemonProbe {
  public:
    [[nodiscard]] bool running() const override;
};
