#pragma once

#include "domain/clock.h"
#include "domain/fit_cache.h"
#include "domain/provider.h"
#include "domain/usage_store.h"

// Keeps the history of which account was seated (had its login in the home
// every session starts in), so a response can be given to the account that
// held the seat when it was made: the switcher moves the seat over, and the
// sessions running keep their folders.
class SeatService {
  public:
    SeatService(const Provider &provider, UsageStore &store, FitCache &cache, const Clock &clock)
        : m_provider(provider), m_store(store), m_cache(cache), m_clock(clock) {}

    // Records the seat when it differs from the last one recorded. With no
    // history yet it starts one: the primary account sat there from the
    // start, until its login was first moved out (when it was, if the
    // switcher says), then the account seated now. A record can move earlier
    // responses to another account, so the shares worked out before it are
    // dropped. It never fails the caller: a seat that can't be written is
    // seen again at the next call.
    void observe();

  private:
    const Provider &m_provider;
    UsageStore &m_store;
    FitCache &m_cache;
    const Clock &m_clock;
};
