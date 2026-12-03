#include "app/budgetrules.h"
#include "qtstd.h"

#include <string_view>

namespace {
QString pct(double value) { return QString::number(value, 'f', 1) + "%"; }
QString est(double value) { return value < 0 ? QStringLiteral("–") : "~" + pct(value); }
}

QVector<Ruling> BudgetRules::judge(const ProviderInfo &provider, const Report &report, const ProjectUsage &project) {
    QVector<Ruling> found;
    // Each window can give a budget ruling and a reserve ruling.
    found.reserve(static_cast<qsizetype>(provider.windows.size()) * 2);
    for (const WindowSpec &w : provider.windows) {
        const WindowUsage u = project.usage(w.id);
        const WindowState *state = report.window(w.id);
        const std::string_view budgetState = u.budgetState();
        if (budgetState == "over" || budgetState == "near") {
            Ruling r;
            r.rule = u.budgetDefault ? "default" : "own";
            r.window = toQt(w.id);
            r.blocked = budgetState == "over";
            r.measure = QStringLiteral("%1 of the plan's %2 limit used, %3 budget %4")
                            .arg(est(u.percent), toQt(w.limitName), u.budgetDefault ? "default" : "own", pct(u.budget));
            // The flag names the window whose number is the budget: the
            // primary one when this window follows it.
            const QString flag = u.budgetFollows.empty() ? toQt(w.id) : toQt(u.budgetFollows);
            r.advice = u.budgetDefault
                           ? QStringLiteral("That is the default budget of every project without its own: give this "
                                            "one its own in the allot app or with `allot budget set %1 --%2 N`, or "
                                            "change the default with `allot budget default --%2 N` (`allot budget "
                                            "default clear` removes it).")
                                 .arg(toQt(project.path), flag)
                           : QStringLiteral("Raise it in the allot app or with `allot budget set %1 --%2 N`.")
                                 .arg(toQt(project.path), flag);
            found.append(r);
        }
        if (state && (u.reserve == "reached" || u.reserve == "near")) {
            Ruling r;
            r.rule = "reserve";
            r.window = toQt(w.id);
            r.blocked = u.reserve == "reached";
            r.measure = QStringLiteral("the plan's %1 limit is at %2, and the last %3 of it is held in reserve")
                            .arg(toQt(w.limitName), pct(state->current), pct(state->reserve));
            r.advice =
                QStringLiteral("Let this project use the reserve with `allot reserve allow %1`, or lower the "
                               "reserve with `allot reserve set --%2 N` (`allot reserve clear` removes it).")
                    .arg(toQt(project.path), state->reserveFollows.empty() ? toQt(w.id) : toQt(state->reserveFollows));
            found.append(r);
        }
    }
    return found;
}

QString BudgetRules::sentence(const ProjectUsage &project, const QVector<Ruling> &rulings, bool blocked) {
    struct Wording {
        QString rule, blockedText, nearText;  // %1 the measures, %2 the project
    };
    static const QVector<Wording> wordings{
        {"own", "%2 is over its budget (%1)", "%2 is near its budget (%1)"},
        {"default", "%2 is over the default budget (%1)", "%2 is near the default budget (%1)"},
        {"reserve", "the plan's reserve is reached (%1) and %2 isn't a reserve user",
         "the plan is near its reserve (%1), which %2 can't use"}};
    QStringList parts;
    QStringList measures;
    QStringList advice;
    for (const Wording &wording : wordings) {
        measures.clear();
        advice.clear();
        for (const Ruling &r : rulings)
            if (r.rule == wording.rule && r.blocked == blocked) {
                measures << r.measure;
                if (!advice.contains(r.advice))
                    advice << r.advice;
            }
        if (measures.isEmpty())
            continue;
        parts << (blocked ? wording.blockedText : wording.nearText).arg(measures.join("; "), project.name)
                     + (blocked ? ". " + advice.join(" ") : QString());
    }
    return parts.join(blocked ? " " : "; ");
}
