#include "infra/notify/notifysend.h"

#include "infra/notify/notificationtext.h"

#include <QProcess>

void NotifySend::notify(const Notification &notification) {
    const NotificationText text = notificationText(notification);
    QProcess::startDetached("notify-send", {"-a", "allot", "-i", "allot", "-u",
                                            notification.critical() ? "critical" : "normal", text.title, text.body});
}
