#pragma once

#include "domain/notifier.h"

#include <QString>

// A notification as words, in the person's language.
struct NotificationText {
    QString title, body;
};
NotificationText notificationText(const Notification &notification);
