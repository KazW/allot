#pragma once

#include "domain/provider.h"
#include "infra/agy/accounts.h"
#include "infra/agy/plan.h"
#include "infra/agy/projects.h"
#include "infra/agy/scanner.h"
#include "infra/agy/setup.h"

// Antigravity's `agy` CLI as a provider: two quota groups (Gemini, and the
// Claude and GPT models agy also offers), each with a 5-hour and a weekly
// window, and the adapters for its transcripts, `agy usage`, and its hook.
class AgyProvider : public Provider {
  public:
    AgyProvider();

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
    AgyAccounts m_accounts;
    AgyPlan m_plan;
    AgyScanner m_scanner;
    AgySetup m_setup;
    AgyProjects m_projects;
};
