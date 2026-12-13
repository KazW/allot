#include "infra/system/daemonprobe.h"

#include <QProcess>

namespace {
constexpr int AskTimeoutMs = 5000;
}

// `systemctl --user is-active` exits 0 only for an active unit. A systemctl that
// isn't there means no unit manager and so no unit; one that doesn't answer in
// time may well be running the daemon, and the database isn't replaced under it.
bool SystemdDaemonProbe::running() const {
    QProcess asked;
    asked.start("systemctl", {"--user", "is-active", "--quiet", "allot.service"});
    if (!asked.waitForStarted(AskTimeoutMs))
        return false;
    if (!asked.waitForFinished(AskTimeoutMs)) {
        asked.kill();
        static_cast<void>(asked.waitForFinished(AskTimeoutMs));
        return true;
    }
    return asked.exitStatus() == QProcess::NormalExit && asked.exitCode() == 0;
}
