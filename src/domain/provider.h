#pragma once

#include "domain/account_source.h"
#include "domain/integration.h"
#include "domain/plan_source.h"
#include "domain/project_resolver.h"
#include "domain/usage_source.h"
#include "domain/window.h"

// A coding agent allot works with: what it is, and the ports to its parts.
// Adding one means writing the adapters behind these and having the
// composition root build it; nothing else changes.
class Provider {
  public:
    Provider() = default;
    Provider(const Provider &) = delete;
    Provider &operator=(const Provider &) = delete;
    Provider(Provider &&) = delete;
    Provider &operator=(Provider &&) = delete;
    virtual ~Provider() = default;
    [[nodiscard]] virtual const ProviderInfo &info() const = 0;
    [[nodiscard]] virtual const AccountSource &accounts() const = 0;
    [[nodiscard]] virtual const PlanSource &plan() const = 0;
    virtual UsageSource &usage() = 0;
    virtual Integration &integration() = 0;
    [[nodiscard]] virtual const ProjectResolver &projects() const = 0;
};
