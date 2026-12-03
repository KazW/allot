#include "infra/agy/accounts.h"

#include "infra/agy/paths.h"
#include "qtstd.h"

Accounts AgyAccounts::accounts() const { return {{{Id, "Antigravity", toStd(AgyPaths::dir()), "", true}}, Id}; }
