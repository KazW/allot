#include "infra/notify/notifysend.h"

#include <QProcess>

void NotifySend::notify(const Notification &notification) {
    QProcess::startDetached("notify-send",
                            {"-a", "allot", "-i", "allot", "-u", notification.critical ? "critical" : "normal",
                             notification.title, notification.body});
}
