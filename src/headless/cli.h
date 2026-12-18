#pragma once

#include "domain/clock.h"
#include "headless/config.h"
#include "infra/curl/fleetclient.h"

#include <cstdint>
#include <ostream>
#include <string>
#include <vector>

// The headless allot: the desktop allot's fleet commands for a machine with
// no desktop, Qt or database. It reads a hub and nothing else.
namespace Headless {
// Exit codes.
constexpr int Done = 0;
constexpr int Failed = 1;    // the hub can't be reached, refused, or has no such thing
constexpr int NotSetUp = 2;  // a command or option it doesn't have, or no hub to ask

// The command line, read.
struct Args {
    std::vector<std::string> words;  // the command and what it acts on ("hub", "pools")
    std::string provider;            // --provider ID
    std::string account;             // --account ID
    bool json = false;
    bool all = false;
    bool help = false;
    bool version = false;
    std::string error;  // the first option it doesn't know, or that lacks its value
};
[[nodiscard]] Args parseArgs(const std::vector<std::string> &args);

// What a command acts on, and where it writes.
struct Context {
    Context(const HeadlessConfig &setUp, HubReader &reader, const Clock &time, std::ostream &output,
            std::ostream &errors)
        : config(setUp), hub(reader), clock(time), out(output), err(errors) {}
    const HeadlessConfig &config;
    HubReader &hub;
    const Clock &clock;
    std::ostream &out;
    std::ostream &err;
    std::string version;  // what --version prints
};

// Runs the command; the exit code.
[[nodiscard]] int run(const Args &args, const Context &context);

// What `allot --help` prints.
[[nodiscard]] std::string usage();

// The system's clock, without Qt.
class WallClock : public Clock {
  public:
    [[nodiscard]] std::int64_t now() const override;
};
}
