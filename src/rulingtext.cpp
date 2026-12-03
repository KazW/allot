#include "rulingtext.h"

#include "qtstd.h"

#include <QStringList>

namespace {
QString pct(double value) { return QString::number(value, 'f', 1) + "%"; }
QString est(double value) { return value < 0 ? QStringLiteral("–") : "~" + pct(value); }
}

QString rulingRule(const Ruling &r) {
    switch (r.rule) {
    case Ruling::Rule::Own:
        return QStringLiteral("own");
    case Ruling::Rule::Default:
        return QStringLiteral("default");
    case Ruling::Rule::Reserve:
        break;
    }
    return QStringLiteral("reserve");
}

QString rulingMeasure(const Ruling &r) {
    if (r.rule == Ruling::Rule::Reserve)
        return QStringLiteral("the plan's %1 limit is at %2, and the last %3 of it is held in reserve")
            .arg(toQt(r.limitName), pct(r.used), pct(r.limit));
    return QStringLiteral("%1 of the plan's %2 limit used, %3 budget %4")
        .arg(est(r.used), toQt(r.limitName), r.rule == Ruling::Rule::Default ? "default" : "own", pct(r.limit));
}

QString rulingAdvice(const Ruling &r) {
    const QString project = toQt(r.project);
    const QString flag = toQt(r.flag);
    switch (r.rule) {
    case Ruling::Rule::Default:
        return QStringLiteral("That is the default budget of every project without its own: give this "
                              "one its own in the allot app or with `allot budget set %1 --%2 N`, or "
                              "change the default with `allot budget default --%2 N` (`allot budget "
                              "default clear` removes it).")
            .arg(project, flag);
    case Ruling::Rule::Own:
        return QStringLiteral("Raise it in the allot app or with `allot budget set %1 --%2 N`.").arg(project, flag);
    case Ruling::Rule::Reserve:
        break;
    }
    return QStringLiteral("Let this project use the reserve with `allot reserve allow %1`, or lower the "
                          "reserve with `allot reserve set --%2 N` (`allot reserve clear` removes it).")
        .arg(project, flag);
}

QString rulingSentence(const ProjectUsage &project, const std::vector<Ruling> &rulings, bool blocked) {
    struct Wording {
        Ruling::Rule rule = Ruling::Rule::Own;
        QString blockedText, nearText;  // %1 the measures, %2 the project
    };
    static const std::vector<Wording> wordings{
        {Ruling::Rule::Own, "%2 is over its budget (%1)", "%2 is near its budget (%1)"},
        {Ruling::Rule::Default, "%2 is over the default budget (%1)", "%2 is near the default budget (%1)"},
        {Ruling::Rule::Reserve, "the plan's reserve is reached (%1) and %2 isn't a reserve user",
         "the plan is near its reserve (%1), which %2 can't use"}};
    QStringList parts;
    for (const Wording &wording : wordings) {
        QStringList measures;
        QStringList advice;
        for (const Ruling &r : rulings)
            if (r.rule == wording.rule && r.blocked == blocked) {
                measures << rulingMeasure(r);
                if (!advice.contains(rulingAdvice(r)))
                    advice << rulingAdvice(r);
            }
        if (measures.isEmpty())
            continue;
        parts << (blocked ? wording.blockedText : wording.nearText).arg(measures.join("; "), toQt(project.name))
                     + (blocked ? ". " + advice.join(" ") : QString());
    }
    return parts.join(blocked ? " " : "; ");
}
