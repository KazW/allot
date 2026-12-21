#pragma once

#include "domain/usage_source.h"

#include <string>

// Adjutant's append-only monthly ledger. It can contain multiple accounts
// and several kinds of credentials; only ChatGPT sign-in usage belongs here.
class ChatGPTScanner : public UsageSource {
  public:
    static constexpr const char *ProviderId = "openai-chatgpt";
    ChatGPTScanner(const std::string &state, std::string project, const std::string &workspace, std::string account);
    [[nodiscard]] const std::string &project() const { return m_project; }
    ScanResult scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress = {}) override;
    ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) override;

  private:
    std::string m_root;
    std::string m_project;
    std::string m_account;
};
