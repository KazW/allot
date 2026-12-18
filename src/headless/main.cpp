// The headless allot: the fleet commands of the desktop allot (status,
// accounts, hub status and pools) for machines without a desktop, reading
// only a hub. No Qt and no database. headless/config.h lists the
// environment it reads; allot --help lists its commands.

#include "headless/cli.h"
#include "headless/config.h"
#include "infra/curl/fleetclient.h"
#include "version.h"

#include <chrono>
#include <cstdlib>
#include <curl/curl.h>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {
// Each answer from the hub, however slow it is.
constexpr std::chrono::seconds MostWait{10};

std::string variable(const std::string &name) {
    const char *value = secure_getenv(name.c_str());
    return value ? value : "";
}
}  // namespace

int main(int argc, char **argv) {
    const std::vector<std::string> words(std::next(argv), std::next(argv, argc));
    const HeadlessConfig config = headlessConfig(variable);
    CurlFleetSource hub(config.hub, MostWait);
    const Headless::WallClock clock{};
    curl_global_init(CURL_GLOBAL_DEFAULT);
    Headless::Context context(config, hub, clock, std::cout, std::cerr);
    context.version = ALLOT_VERSION;
    const int result = Headless::run(Headless::parseArgs(words), context);
    curl_global_cleanup();
    return result;
}
