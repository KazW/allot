#pragma once

#include "domain/reading.h"
#include "domain/plan_source.h"
#include "domain/usage_store.h"

#include <QString>
#include <string>
#include <QVector>
#include <utility>
#include <vector>

// Takes the plan's official readings into the store.
class ReadingService {
  public:
    // For one provider's readings: it stamps its id on what it records.
    ReadingService(UsageStore &store, std::string provider) : m_store(store), m_provider(std::move(provider)) {}

    // Stores the readings that changed since the last one of their series (or
    // are five minutes newer), so an idle status line doesn't flood the
    // store. Returns how many were stored.
    int record(const std::vector<Reading> &readings);
    // Records whatever a source holds now.
    int import(const PlanSource &source, const QString &primary);

  private:
    UsageStore &m_store;
    std::string m_provider;
};
