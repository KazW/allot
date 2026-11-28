#pragma once

#include "domain/reading.h"
#include "domain/reading_source.h"
#include "domain/usage_store.h"

#include <QVector>

// Takes the plan's official readings into the store.
class ReadingService {
  public:
    explicit ReadingService(UsageStore &store) : m_store(store) {}

    // Stores the readings that changed since the last one of their series (or
    // are five minutes newer), so an idle status line doesn't flood the
    // store. Returns how many were stored.
    int record(const QVector<Reading> &readings);
    // Records whatever a source holds now.
    int import(const ReadingSource &source, const QString &primary);

  private:
    UsageStore &m_store;
};
