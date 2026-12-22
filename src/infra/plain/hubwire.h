#pragma once

#include "domain/hub_store.h"
#include "domain/outcome.h"

#include <string>
#include <string_view>

// The sending side of the hub's wire format (described in
// infra/http/hubjson.h), shared by every program that pushes.
namespace Plain {
std::string pushText(const IngestBatch &batch);
// What the hub's answer to a push means: a failure, with the hub's own reason
// when it gave one, unless it says it stored the push.
// `limits`: the push had limits in it, which a hub older than them would drop
// without a word; one that doesn't say it took them didn't.
Outcome pushOutcome(long status, std::string_view body, bool limits = false);
}
