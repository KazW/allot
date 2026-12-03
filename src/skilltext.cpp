#include "skilltext.h"

#include "qtstd.h"

#include <QFile>
#include <QString>
#include <QStringList>

namespace {
// "`weekly.percent` / `session.percent`": a field of every window.
QString fields(const ProviderInfo &info, const QString &field) {
    QStringList each;
    each.reserve(static_cast<qsizetype>(info.windows.size()));
    for (const WindowSpec &w : info.windows)
        each << toQt(w.id) + "." + field;
    return each.join("` / `");
}

QByteArray fill(const ProviderInfo &info, QString text) {
    QStringList hints;
    for (const WindowSpec &w : info.windows)
        if (!w.hint.empty())
            hints << "- `" + toQt(w.id) + "`: " + toQt(w.limitName) + ", " + toQt(w.hint) + ".";
    text.replace("@PLAN@", toQt(info.planName));
    text.replace("@AGENT@", toQt(info.name));
    text.replace("@LIMITS@", limitNames(info));
    text.replace("@PERCENTS@", fields(info, "percent"));
    text.replace("@BUDGETS@", fields(info, "budget"));
    text.replace("@HINTS@", hints.join("\n"));
    text.replace("@FIRST@", toQt(info.primary().id));
    return text.toUtf8();
}
}

QByteArray budgetSkill(const ProviderInfo &info) {
    QFile skill(":/skill/budget/SKILL.md");
    if (!skill.open(QIODevice::ReadOnly))
        return {};
    return fill(info, QString::fromUtf8(skill.readAll()));
}

// "weekly, daily and monthly": the provider's limits in a sentence.
QString limitNames(const ProviderInfo &info) {
    QStringList names;
    names.reserve(static_cast<qsizetype>(info.windows.size()));
    for (const WindowSpec &w : info.windows)
        names << toQt(w.limitName);
    const QString last = names.takeLast();
    return names.isEmpty() ? last : names.join(", ") + " and " + last;
}
