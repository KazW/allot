#pragma once

#include <string>
#include <string_view>

// The composition root of the headless allot: the providers it knows by name.
// It reads only the hub, so a provider is an id the hub's pools carry; these
// name the built-in ones for people.

// The provider it asks the hub about when none is named.
[[nodiscard]] std::string_view headlessDefaultProvider();

// A provider's name for people; the id itself for one that isn't built in.
[[nodiscard]] std::string headlessProviderName(const std::string &id);
