#pragma once

#include "domain/fit.h"
#include "domain/shares.h"

#include <QString>

// A fit and when it was made.
struct CachedFit {
    Fit fit;
    qint64 at = 0;  // ms since epoch; 0 when nothing is cached
};

// What a report remembers between calls, for a provider's account: the fits,
// so it doesn't refit on every call (a cached fit with an empty window means
// there is none), and the shares it gave the projects, so a share doesn't
// move when the fit does.
class FitCache {
  public:
    virtual ~FitCache() = default;
    [[nodiscard]] virtual CachedFit load(const QString &provider, const QString &account,
                                         const QString &window) const = 0;
    virtual void save(const QString &provider, const QString &account, const QString &window,
                      const CachedFit &cached) = 0;
    // The shares last given in a window; empty (start 0) when there are none,
    // and marked failed when the store couldn't be read.
    [[nodiscard]] virtual WindowShares loadShares(const QString &provider, const QString &account,
                                                  const QString &window) const = 0;
    // Whether the shares were saved (a stale writer's, dropped on purpose, counts as saved).
    [[nodiscard]] virtual bool saveShares(const QString &provider, const QString &account, const QString &window,
                                          const WindowShares &shares) = 0;
};
