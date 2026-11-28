#pragma once

#include "domain/notifier.h"

// Desktop notifications through notify-send.
class NotifySend : public Notifier {
  public:
    void notify(const Notification &notification) override;
};
