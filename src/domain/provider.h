#pragma once

#include "domain/account_source.h"
#include "domain/integration.h"
#include "domain/plan_source.h"
#include "domain/project_resolver.h"
#include "domain/usage_source.h"
#include "domain/window.h"

// The part of a provider that a report is made from: what it declares, its
// accounts, and its plan's readings. A hub has this much of a provider whose
// agent runs on other machines.
class MeteredPlan {
  public:
    MeteredPlan() = default;
    MeteredPlan(const MeteredPlan &) = delete;
    MeteredPlan &operator=(const MeteredPlan &) = delete;
    MeteredPlan(MeteredPlan &&) = delete;
    MeteredPlan &operator=(MeteredPlan &&) = delete;
    virtual ~MeteredPlan() = default;
    [[nodiscard]] virtual const ProviderInfo &info() const = 0;
    [[nodiscard]] virtual const AccountSource &accounts() const = 0;
    [[nodiscard]] virtual const PlanSource &plan() const = 0;
};

// A coding agent allot works with: what it is, and the ports to its parts.
// Adding one means writing the adapters behind these and having the
// composition root build it; nothing else changes.
class Provider : public MeteredPlan {
  public:
    virtual UsageSource &usage() = 0;
    virtual Integration &integration() = 0;
    [[nodiscard]] virtual const ProjectResolver &projects() const = 0;
};
