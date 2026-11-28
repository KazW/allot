#pragma once

#include "domain/fit.h"

#include <QString>

// A fit and when it was made.
struct CachedFit {
    Fit fit;
    qint64 at = 0;  // ms since epoch; 0 when nothing is cached
};

// Where a provider's account's fits are kept, so a report doesn't refit on every call.
// A cached fit with an empty window means there is none.
class FitCache {
  public:
    virtual ~FitCache() = default;
    [[nodiscard]] virtual CachedFit load(const QString &provider, const QString &account,
                                         const QString &window) const = 0;
    virtual void save(const QString &provider, const QString &account, const QString &window,
                      const CachedFit &cached) = 0;
};
