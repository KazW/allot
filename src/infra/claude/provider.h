#pragma once

#include "domain/provider.h"
#include "infra/claude/accounts.h"
#include "infra/claude/plan.h"
#include "infra/claude/projects.h"
#include "infra/claude/scanner.h"
#include "infra/claude/setup.h"

// Claude Code as a provider: what it is, the limit windows its plans have,
// what its models cost against each other, and the adapters for its parts:
// transcripts, Omarchy's polling of the plan, the accounts, and the hook,
// status line and MCP registration.
class ClaudeProvider : public Provider {
  public:
    ClaudeProvider();

    // The declaration alone, for code that needs no adapters.
    static ProviderInfo describe();

    [[nodiscard]] const ProviderInfo &info() const override { return m_info; }
    [[nodiscard]] const AccountSource &accounts() const override { return m_accounts; }
    [[nodiscard]] const PlanSource &plan() const override { return m_plan; }
    UsageSource &usage() override { return m_scanner; }
    Integration &integration() override { return m_setup; }
    [[nodiscard]] const ProjectResolver &projects() const override { return m_projects; }

  private:
    ProviderInfo m_info;
    ClaudeAccounts m_accounts;
    ClaudePlan m_plan;
    Scanner m_scanner;
    ClaudeSetup m_setup;
    ClaudeProjects m_projects;
};
