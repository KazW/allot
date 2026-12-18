#pragma once

#include "domain/fleet.h"

#include <QString>
#include <utility>

// The fleet's last answers, one private file each in a private folder
// (allot's state folder's fleet-cache/): pools.json, and status-<provider>-<account>.json
// with both names percent-encoded. Each file is {"fetchedAt": ms, "payload": {...}},
// written whole or not at all.
class FleetCacheFiles : public FleetCache {
  public:
    explicit FleetCacheFiles(QString folder) : m_folder(std::move(folder)) {}

    [[nodiscard]] std::optional<FleetCached> loadPools() const override;
    [[nodiscard]] bool savePools(const FleetCached &pools) override;
    [[nodiscard]] std::optional<FleetCached> loadStatus(const std::string &provider,
                                                        const std::string &account) const override;
    [[nodiscard]] bool saveStatus(const std::string &provider, const std::string &account,
                                  const FleetCached &status) override;

  private:
    [[nodiscard]] static QString statusFile(const std::string &provider, const std::string &account);
    [[nodiscard]] std::optional<FleetCached> load(const QString &file) const;
    [[nodiscard]] bool save(const QString &file, const FleetCached &read) const;
    QString m_folder;
};
