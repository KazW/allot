#pragma once

#include <QString>
#include <QStringList>

// The fleet's side of `allot status` and `allot accounts` (with --fleet): what
// the hub this machine is connected to says of a provider's plan, or what it
// said last when it can't be reached. An answer read moments ago is shown
// again without asking; --fresh always asks.
namespace Cli {
int fleetStatus(const QString &providerId, const QStringList &args);
int fleetAccounts(const QString &providerId, const QStringList &args);
}
