#pragma once

#include <QString>

// Every location allot itself reads or writes, each overridable from the
// environment so the test suites can point the binary at a temp directory
// instead of the user's real data. (A provider's own locations are its
// adapter's.)
namespace Paths {
// allot's own state: ALLOT_STATE_DIR or $XDG_STATE_HOME/allot.
QString stateDir();
QString database();
// allot's config: ALLOT_CONFIG_DIR or $XDG_CONFIG_HOME/allot.
QString configDir();
QString budgets();
// The hub's database (`allot hub`): ALLOT_HUB_DB, else hub.db in the state directory.
QString hubDatabase();
// The hub this machine pushes to (~/.config/allot/hub; see infra/http/hubclient.h).
QString hubConnection();
}
