#pragma once

#include "domain/budgets.h"

#include <QJsonObject>

// The budgets file's JSON, and back. Reading takes what is well-formed (numbers
// where shares go, strings where names go) and leaves the rest of the cleaning
// to Budgets::load; writing leaves a section out while it is empty.
QJsonObject budgetsJson(const Budgets &budgets);
void readBudgetsJson(Budgets &budgets, const QJsonObject &json);
// A budget's shares as {window id: percent}.
QJsonObject sharesObject(const Budget &budget);
