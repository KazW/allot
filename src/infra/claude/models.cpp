#include "infra/claude/models.h"

namespace ClaudeModels {
QString family(const QString &model, const QString &speed) {
    const QString m = model.toLower();
    QString family = "other";
    for (const char *name : {"fable", "opus", "sonnet", "haiku"}) {
        if (m.contains(QLatin1String(name))) {
            family = QLatin1String(name);
            break;
        }
    }
    return speed == QLatin1String("fast") ? family + "-fast" : family;
}
}
