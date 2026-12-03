#include "infra/notify/notificationtext.h"

#include "qtstd.h"

#include <QCoreApplication>

namespace {
QString percent(double value) { return QString::number(value, 'f', 1) + "%"; }
QString say(const char *text) { return QCoreApplication::translate("Daemon", text); }
}

NotificationText notificationText(const Notification &n) {
    const QString which = QCoreApplication::translate("Daemon", qPrintable(toQt(n.window)));
    const QString project = toQt(n.project);
    using Kind = Notification::Kind;
    switch (n.kind) {
    case Kind::ReserveNear:
    case Kind::ReserveReached: {
        const QString title = n.kind == Kind::ReserveReached ? say("The plan's %1 reserve is reached")
                                                             : say("The plan's %1 reserve is about to be reached");
        return {title.arg(which), say("~%1 of the plan used, the last %2 is held for reserve users; "
                                      "every other project is blocked once it is reached")
                                      .arg(percent(n.percent), percent(n.limit))};
    }
    case Kind::BudgetNear:
    case Kind::BudgetOver:
        break;
    }
    const bool over = n.kind == Kind::BudgetOver;
    // A project the default budget holds has none of its own: say so.
    const QString title =
        n.byDefault ? (over ? say("%1 is over the default %2 budget") : say("%1 is near the default %2 budget"))
                          .arg(project, which)
                    : (over ? say("%1 is over its %2 budget") : say("%1 is near its %2 budget")).arg(project, which);
    return {title, say("~%1 of the plan used, budget %2").arg(percent(n.percent), percent(n.limit))};
}
