#pragma once

#include "domain/fit.h"
#include "domain/shares.h"

#include <cstdint>
#include <string>

// A fit and when it was made.
struct CachedFit {
    Fit fit;
    std::int64_t at = 0;  // ms since epoch; 0 when nothing is cached
};

// What a report remembers between calls, for a provider's account: the fits,
// so it doesn't refit on every call (a cached fit with an empty window means
// there is none), and the shares it gave the projects, so a share doesn't
// move when the fit does.
class FitCache {
  public:
    FitCache() = default;
    FitCache(const FitCache &) = delete;
    FitCache &operator=(const FitCache &) = delete;
    FitCache(FitCache &&) = delete;
    FitCache &operator=(FitCache &&) = delete;
    virtual ~FitCache() = default;
    [[nodiscard]] virtual CachedFit load(const std::string &provider, const std::string &account,
                                         const std::string &window) const = 0;
    virtual void save(const std::string &provider, const std::string &account, const std::string &window,
                      const CachedFit &cached) = 0;
    // The shares last given in a window; empty (start 0) when there are none,
    // and marked failed when the store couldn't be read.
    [[nodiscard]] virtual WindowShares loadShares(const std::string &provider, const std::string &account,
                                                  const std::string &window) const = 0;
    // Saves shares, merged with what is stored when the window is the same: a
    // share never falls. `reading` is the plan's reading the shares were
    // worked out against (-1 for none); what they would add to the stored
    // shares is cut back to the room the reading leaves, so reports built
    // from the same state that grow different projects can't together
    // exceed it. When the stored shares already exceed the reading and the new
    // ones don't, the new ones replace them (see replacesStored). Returns the shares as stored afterwards, which the
    // caller should report instead of its own. A window older than the stored one is a stale writer's: it is dropped
    // and `shares` comes back. `failed` is set on the result when the store couldn't save.
    virtual WindowShares saveShares(const std::string &provider, const std::string &account, const std::string &window,
                                    const WindowShares &shares, double reading = -1) = 0;
    // Drops every retained share of the provider, for every account and
    // window, and starts a new share generation, so shares worked out from
    // what came before can't be saved back (a repair of the usage rows does
    // the same). The next report rebuilds them from the fit of the day.
    // Returns false when the store couldn't.
    [[nodiscard]] virtual bool clearShares(const std::string &provider) = 0;
};
