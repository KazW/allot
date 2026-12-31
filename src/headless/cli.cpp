#include "headless/cli.h"

#include "app/fleetviewservice.h"
#include "headless/skills.h"
#include "headless/text.h"
#include "infra/plain/huburl.h"
#include "infra/plain/json.h"
#include "runtime.headless.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

namespace {
using Headless::Args;
using Headless::Context;

// The hub's pools, asked for once however often a command needs them.
class Remembered : public FleetSource {
  public:
    explicit Remembered(FleetSource &source) : m_source(source) {}
    FleetFetch pools() override {
        if (!m_pools)
            m_pools = m_source.pools();
        return *m_pools;
    }
    FleetFetch status(const std::string &provider, const std::string &account) override {
        return m_source.status(provider, account);
    }

  private:
    FleetSource &m_source;
    std::optional<FleetFetch> m_pools;
};

// No last answers to fall back on: the headless allot keeps nothing.
class NoCache : public FleetCache {
  public:
    [[nodiscard]] std::optional<FleetCached> loadPools() const override { return std::nullopt; }
    [[nodiscard]] bool savePools(const FleetCached & /*pools*/) override { return true; }
    [[nodiscard]] std::optional<FleetCached> loadStatus(const std::string & /*provider*/,
                                                        const std::string & /*account*/) const override {
        return std::nullopt;
    }
    [[nodiscard]] bool saveStatus(const std::string & /*provider*/, const std::string & /*account*/,
                                  const FleetCached & /*status*/) override {
        return true;
    }
};

// What a command needs of the hub's fleet.
struct Fleet {
    explicit Fleet(const Context &context) : source(context.hub), view(source, cache, context.clock) {}
    Remembered source;
    NoCache cache;
    FleetViewService view;
};

int fail(const Context &context, const std::string &message, bool json, int code = Headless::Failed) {
    if (json)
        context.out << Headless::errorJson(message) << '\n';
    context.err << "allot: " << message << '\n';
    return code;
}

bool setFlag(Args &args, const std::string &arg) {
    if (arg == "--json")
        args.json = true;
    else if (arg == "--all")
        args.all = true;
    else if (arg == "--help" || arg == "-h")
        args.help = true;
    else if (arg == "--version")
        args.version = true;
    // The desktop allot's switches to the fleet, and past what it keeps: here
    // there is nothing else, and nothing is kept.
    else if (arg != "--fleet" && arg != "--fresh")
        return false;
    return true;
}

// Whether the words name a command the headless allot has.
bool isHeadless(const std::vector<std::string> &words) {
    if (words.front() == "skills")
        return true;  // The rest is checked by skillsCommand, which points to the list.
    if (words.size() == 1)
        return words.front() == "status" || words.front() == "accounts";
    return words.size() == 2 && words.front() == "hub" && (words.back() == "status" || words.back() == "pools");
}

std::string joined(const std::vector<std::string> &words) {
    std::string text;
    for (const std::string &word : words)
        text += (text.empty() ? "" : " ") + word;
    return text;
}

// The provider named, else the default when the hub has it (or can't say),
// else the first the hub names.
std::string providerFor(const Args &args, const Context &context, FleetSource &source) {
    if (!args.provider.empty())
        return args.provider;
    if (!context.config.provider.empty())
        return context.config.provider;
    std::string fallback(headlessDefaultProvider());
    const FleetFetch pools = source.pools();
    const bool has = std::any_of(pools.pools.cbegin(), pools.pools.cend(),
                                 [&fallback](const FleetPoolRef &pool) { return pool.provider == fallback; });
    // Never a pool that names no provider: the fleet can't be asked for one.
    const auto named = std::find_if(pools.pools.cbegin(), pools.pools.cend(),
                                    [](const FleetPoolRef &pool) { return !pool.provider.empty(); });
    if (pools.kind != FleetFetch::Kind::Ok || named == pools.pools.cend() || has)
        return fallback;
    return named->provider;
}

// The account named, else the fleet's first of the provider; empty, with the
// reason printed, when there is none.
std::string accountFor(const Args &args, const Context &context, Fleet &fleet, const std::string &provider) {
    if (!args.account.empty())
        return args.account;
    if (!context.config.account.empty())
        return context.config.account;
    const FleetViewService::Accounts accounts = fleet.view.accounts(provider);
    const std::string chosen = FleetViewService::pick(accounts.accounts, {});
    if (chosen.empty())
        fail(context, accounts.ok ? "The hub has no account of " + provider + " yet" : accounts.error, args.json);
    return chosen;
}

int statusCommand(const Args &args, const Context &context) {
    Fleet fleet(context);
    const std::string provider = providerFor(args, context, fleet.source);
    const std::string account = accountFor(args, context, fleet, provider);
    if (account.empty())
        return Headless::Failed;
    const FleetViewService::View view = fleet.view.status(provider, account);
    if (!view.ok)
        return fail(context, view.error, args.json);
    if (args.json) {
        context.out << Headless::withFreshness(view.payload, view.stale, view.fetchedAt, view.error) << '\n';
        return Headless::Done;
    }
    context.out << Headless::bannerText(headlessProviderName(provider) + ", account " + account, view.stale,
                                        view.fetchedAt, view.error)
                << Headless::statusText(view.payload, args.all);
    return Headless::Done;
}

int accountsCommand(const Args &args, const Context &context) {
    Fleet fleet(context);
    const std::string provider = providerFor(args, context, fleet.source);
    const FleetViewService::Accounts accounts = fleet.view.accounts(provider);
    if (!accounts.ok)
        return fail(context, accounts.error, args.json);
    const std::string mine = args.account.empty() ? context.config.account : args.account;
    const std::string active = FleetViewService::pick(accounts.accounts, mine);
    if (args.json) {
        context.out << Headless::withFreshness(Headless::accountsJson(accounts.accounts, active), accounts.stale,
                                               accounts.fetchedAt, accounts.error)
                    << '\n';
        return Headless::Done;
    }
    context.out << Headless::bannerText(headlessProviderName(provider), accounts.stale, accounts.fetchedAt,
                                        accounts.error);
    for (const std::string &id : accounts.accounts)
        context.out << (id == active ? "* " : "  ") << id << '\n';
    return Headless::Done;
}

// The hub's address and whether it answers; never what proves who is asking.
int hubStatusCommand(const Args &args, const Context &context) {
    const std::string &url = context.config.hub.url;
    const FleetFetch health = context.hub.health();
    const bool answers = health.kind == FleetFetch::Kind::Ok;
    if (args.json) {
        context.out << R"({"configured":true,"url":)" << Plain::jsonString(url) << R"(,"reachable":)"
                    << (answers ? "true" : "false");
        if (!answers)
            context.out << R"(,"error":)" << Plain::jsonString(health.error);
        context.out << "}\n";
    } else {
        context.out << "Connected to " << url << '\n' << (answers ? "The hub answers\n" : "");
        if (!answers)
            context.err << "allot: " << health.error << '\n';
    }
    return answers ? Headless::Done : Headless::Failed;
}

int hubPoolsCommand(const Args &args, const Context &context) {
    const FleetFetch pools = context.hub.pools();
    if (pools.kind != FleetFetch::Kind::Ok)
        return fail(context, pools.error, args.json);
    context.out << (args.json ? pools.payload + "\n" : Headless::poolsText(pools.payload));
    return Headless::Done;
}

constexpr const char *SkillsUsage = "usage: allot skills COMMAND [--json]\n"
                                    "How to use allot, as Markdown for an agent to read. It needs no hub.\n"
                                    "\n"
                                    "Commands:\n"
                                    "  list                each skill's name and what it is for\n"
                                    "  show NAME           the skill's whole text\n";

// Asks nothing of the hub or the environment: the skill says how to set them up.
int skillsCommand(const Args &args, const Context &context) {
    const auto mistake = [&](const std::string &what) {
        return fail(context, what + " (allot skills list names the skills)", args.json, Headless::NotSetUp);
    };
    const std::vector<std::string> &words = args.words;
    if (words.size() == 1) {
        context.out << SkillsUsage;
        return Headless::Done;
    }
    const std::vector<Headless::Skill> skills = Headless::skills();
    if (words[1] == "list" && words.size() == 2) {
        context.out << (args.json ? Headless::skillsJson(skills) + "\n" : Headless::skillsText(skills));
        return Headless::Done;
    }
    if (words[1] != "show")
        return mistake("No such command: '" + joined(words) + "'");
    if (words.size() != 3)
        return mistake("allot skills show takes one skill's name");
    const auto found = std::find_if(skills.cbegin(), skills.cend(),
                                    [&words](const Headless::Skill &skill) { return skill.name == words[2]; });
    if (found == skills.cend())
        return mistake("No skill is named '" + words[2] + "'");
    context.out << (args.json ? Headless::skillJson(*found) + "\n" : found->content);
    return Headless::Done;
}
}  // namespace

namespace Headless {
Args parseArgs(const std::vector<std::string> &args) {
    Args parsed;
    // Only the first mistake is told.
    const auto mistake = [&parsed](const std::string &what) {
        if (parsed.error.empty())
            parsed.error = what;
    };
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &arg = args[i];
        if (arg == "--provider" || arg == "--account") {
            if (i + 1 < args.size())
                (arg == "--provider" ? parsed.provider : parsed.account) = args[++i];
            else
                mistake(arg + " needs a value");
        } else if (arg.rfind('-', 0) != 0) {
            parsed.words.push_back(arg);
        } else if (!setFlag(parsed, arg)) {
            mistake("Unknown option " + arg);
        }
    }
    return parsed;
}

int run(const Args &args, const Context &context) {
    const std::string command = args.words.empty() ? std::string() : args.words.front();
    if (args.version || command == "version") {
        context.out << "allot " << context.version << '\n';
        return Done;
    }
    if (args.help || command == "help") {
        context.out << usage();
        return Done;
    }
    if (command.empty()) {
        context.err << usage();
        return NotSetUp;
    }
    const bool connect = args.words.size() >= 3 && args.words[0] == "hub" && args.words[1] == "connect";
    if (connect && !Plain::safeHubUrl(args.words[2]))
        return fail(context, Plain::hubUrlProblem(args.words[2]), args.json, NotSetUp);
    if (!isHeadless(args.words))
        return fail(context,
                    "'" + (connect ? "hub connect" : joined(args.words))
                        + "' needs the desktop allot: this is the headless allot, which only reads a hub "
                          "(allot --help lists what it does)",
                    args.json, NotSetUp);
    if (!args.error.empty())
        return fail(context, args.error + " (allot --help lists the options)", args.json, NotSetUp);
    if (command == "skills")
        return skillsCommand(args, context);
    if (!context.config.error.empty())
        return fail(context, context.config.error, args.json, NotSetUp);
    if (command == "status")
        return statusCommand(args, context);
    if (command == "accounts")
        return accountsCommand(args, context);
    return args.words.back() == "status" ? hubStatusCommand(args, context) : hubPoolsCommand(args, context);
}

std::string usage() {
    return "usage: allot COMMAND [--json]\n"
           "The headless allot: what an allot hub says of the fleet, for a machine with no\n"
           "desktop. It keeps nothing and reads nothing but the hub.\n"
           "\n"
           "Commands:\n"
           "  status [--fleet] [--json] [--all] [--provider ID] [--account ID]\n"
           "                      a plan's windows (--all: and each project's share)\n"
           "  accounts [--fleet] [--json] [--provider ID]\n"
           "                      the provider's accounts the hub has pools for\n"
           "  hub status [--json] the hub's address, and whether it answers\n"
           "  hub pools [--json]  every pool and its headroom\n"
           "  skills list [--json], skills show NAME [--json]\n"
           "                      how to use allot, for an agent to read; needs no hub\n"
           "  --version, --help\n"
           "\n"
           "Environment:\n"
           "  ALLOT_HUB_URL       the hub: https://..., or http://127.0.0.1:PORT; required\n"
           "  ALLOT_TOKEN_FILE    a file holding an alk_ key\n"
           "  ALLOT_CLIENT_CERT, ALLOT_CLIENT_KEY\n"
           "                      PEM files for mTLS, without a token file (else\n"
           "                      ADJUTANT_TLS_CERT, ADJUTANT_TLS_KEY)\n"
           "  ALLOT_CA_CERT       the authorities to trust (else ADJUTANT_TLS_CA, else the\n"
           "                      system's)\n"
           "  ALLOT_PROVIDER      the provider without --provider (else "
           + std::string(headlessDefaultProvider())
           + ", or the hub's first)\n"
             "  ALLOT_ACCOUNT       the account without --account (else the hub's first)\n";
}

std::int64_t WallClock::now() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}
}
