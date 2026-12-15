#pragma once

#include <QStringList>

namespace Cli {
// `allot hub serve | key add|list|revoke | alias | pools`: the fleet's hub,
// which every machine pushes its usage to (see docs/fleet-rollup.md).
int hub(const QStringList &arguments);
}
