#pragma once

#include "domain/window.h"

#include <QByteArray>
#include <QString>

// The budget skill, filled in for one provider: a template over its
// declaration, so no window is named in the text itself. Empty when the
// template can't be read from the binary's resources.
QByteArray budgetSkill(const ProviderInfo &info);

// "weekly, daily and monthly": the provider's limits in a sentence.
QString limitNames(const ProviderInfo &info);
