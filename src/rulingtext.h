#pragma once

#include "app/budgetrules.h"

#include <QString>
#include <vector>

// What a ruling says, in words: how far over or near the limit the project is,
// and how to change the rule. The core hands over facts (see Ruling).

// The rule's name in JSON: "own", "default" or "reserve".
QString rulingRule(const Ruling &ruling);
// "~22.0% of the plan's weekly limit used, own budget 15.0%"
QString rulingMeasure(const Ruling &ruling);
// How to change the rule, naming the window whose number to change.
QString rulingAdvice(const Ruling &ruling);
// One sentence for the agent: blocked rulings when there are any (those are
// what stops the prompt), else the near ones. Empty when none.
QString rulingSentence(const ProjectUsage &project, const std::vector<Ruling> &rulings, bool blocked);
