#pragma once

#include "domain/usage_source.h"

#include <cstdint>
#include <string>

// Adjutant's append-only monthly ledger. It can contain multiple accounts
// and several kinds of credentials; only ChatGPT sign-in usage belongs here.
class ChatGPTScanner : public UsageSource {
  public:
    static constexpr const char *ProviderId = "openai-chatgpt";
    // The limits its accounts hit are in a ledger of their own (limits/), read
    // only for whoever passes them on.
    enum class Reads : std::uint8_t { Usage, UsageAndLimits };
    ChatGPTScanner(const std::string &state, std::string project, const std::string &workspace, std::string account,
                   Reads reads = Reads::Usage);
    [[nodiscard]] const std::string &project() const { return m_project; }
    ScanResult scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress = {}) override;
    ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) override;

  private:
    // Gives what was read the project and the account it was told, if any.
    void attribute(ScanBatch &batch) const;

    std::string m_root;
    std::string m_limits;  // empty: not read
    std::string m_project;
    std::string m_account;
};
