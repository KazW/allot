// allot-push: sends the usage of the agent on this machine to an allot hub and
// exits. For machines without a desktop: it needs neither Qt nor a database.
// push/config.h lists the environment it reads.

#include "app/relayservice.h"
#include "infra/curl/hubclient.h"
#include "infra/plain/filelock.h"
#include "infra/plain/files.h"
#include "infra/plain/json.h"
#include "infra/plain/pushstate.h"
#include "push/config.h"
#include "runtime.push.h"
#include "version.h"

#include <chrono>
#include <cstdlib>
#include <curl/curl.h>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace {
// Whoever runs it after a turn stops it at 15 seconds; done by itself before that.
constexpr std::chrono::seconds MostTime{12};
// No new batch starts once this little is left, so the last request has the
// time to finish instead of being cut off by the deadline.
constexpr std::chrono::seconds SendReserve{3};

// Exit codes.
constexpr int Sent = 0;
constexpr int NotSent = 1;
constexpr int NotSetUp = 2;

std::string variable(const std::string &name) {
    const char *value = secure_getenv(name.c_str());
    return value ? value : "";
}

std::string problemText(const RelayService::Report &report) {
    switch (report.problem) {
    case RelayService::Problem::None:
        break;
    case RelayService::Problem::Refused:
        return report.reason;
    case RelayService::Problem::NotKept:
        return "Sent, but couldn't record how far: it will be sent again";
    case RelayService::Problem::OutOfTime:
        return "Out of time; the rest goes with the next push";
    case RelayService::Problem::Unread:
        return "Couldn't read " + std::to_string(report.unread) + " of the files or folders";
    }
    return {};
}

int push(const PushConfig &config, const std::vector<PushSource> &sources, bool json) {
    const auto deadline = std::chrono::steady_clock::now() + MostTime;
    if (!Plain::makePrivateFolder(config.stateFolder)) {
        std::cerr << "allot-push: can't keep a private folder at " << config.stateFolder << '\n';
        return NotSent;
    }
    const Plain::FileLock lock(config.stateFolder + "/push.lock", MostTime / 2);
    if (!lock.held()) {
        std::cerr << "allot-push: another push is still running, or its lock can't be opened\n";
        return NotSent;
    }
    Plain::CursorFiles cursors(config.stateFolder);
    CurlHubClient hub(config.hub, deadline);
    int result = Sent;
    for (const PushSource &source : sources) {
        if (!Plain::isDirectory(source.folder)) {
            std::cerr << "allot-push: " << source.provider << ": " << source.folder << " isn't a folder it can read\n";
            result = NotSent;
            continue;
        }
        RelayService::Setup setup{source.provider, config.machine, config.account,
                                  source.project.value_or(config.project)};
        setup.outOfTime = [deadline] { return std::chrono::steady_clock::now() >= deadline - SendReserve; };
        setup.attribution = source.attribution;
        RelayService relay(std::move(setup), *source.usage, cursors, hub);
        const RelayService::Report report = relay.relay();
        if (!json)
            std::cout << source.provider << ": " << report.messages << " sent"
                      << (report.limits > 0 ? ", " + std::to_string(report.limits) + " limits" : "") << '\n';
        if (report.problem != RelayService::Problem::None) {
            std::cerr << "allot-push: " << source.provider << ": " << problemText(report) << '\n';
            result = NotSent;
        }
    }
    return result;
}
}  // namespace

int main(int argc, char **argv) {
    const std::vector<std::string> args(std::next(argv), std::next(argv, argc));
    if (args.size() == 1 && args.front() == "--version") {
        std::cout << "allot-push " << ALLOT_VERSION << '\n';
        return Sent;
    }
    const bool json = args.size() == 1 && args.front() == "--json";
    if (!args.empty() && !json) {
        std::cerr
            << "usage: allot-push [--version | --json]\nIt is set up through its environment: see docs/allot-push.md\n";
        return NotSetUp;
    }
    const PushConfig config = pushConfig(variable);
    const std::vector<PushSource> sources = pushSources(variable);
    if (!config.error.empty() || sources.empty()) {
        const std::string message = config.error.empty() ? NoPushSources : config.error;
        std::cerr << "allot-push: " << message << '\n';
        if (json)
            std::cout << R"({"ok":false,"error":)" << Plain::jsonString(message) << "}\n";
        return NotSetUp;
    }
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const int result = push(config, sources, json);
    if (json)
        std::cout << (result == Sent ? R"({"ok":true})" : R"({"ok":false,"error":"Push failed; see stderr"})") << '\n';
    curl_global_cleanup();
    return result;
}
