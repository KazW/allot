#include "headless/config.h"

HeadlessConfig headlessConfig(const Environment &env) {
    HeadlessConfig config;
    config.hub = hubAccessOf(env);
    config.provider = env("ALLOT_PROVIDER");
    config.account = env("ALLOT_ACCOUNT");
    config.error = hubAccessProblem(config.hub);
    return config;
}
