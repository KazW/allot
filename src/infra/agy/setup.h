#pragma once

#include "domain/integration.h"

// What agy sends its hook, and (until `allot agy setup` exists) nothing to
// connect: the parts report as not set up and connecting says so.
class AgySetup : public Integration {
  public:
    [[nodiscard]] SetupStatus status() const override;
    SetupResult connect(const SetupRequest &request) override;
    SetupResult disconnect() override;
    // The hook payload (camelCase JSON): the session is the root
    // conversation (else the conversation), the transcript is transcriptPath,
    // and the directories are cwd, then each workspace path. Readings are
    // empty: the hook input carries none.
    [[nodiscard]] SessionEvent sessionEvent(const std::string &payload) const override;
};
