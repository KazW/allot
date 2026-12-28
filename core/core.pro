# allot-core: src/domain and src/app as a static library of their own.
#
# The core is the C++17 standard library alone (docs/code-standards.md,
# section 3), so this project has no Qt: no module, no include path, no
# Qt define. It is compiled with -fno-exceptions -fno-rtti, which makes the
# core's rule "errors are values, no downcasting" a compile error instead of
# a convention. The app and the tests link it; the shipped artifact is still
# the one allot binary.

TEMPLATE = lib
TARGET = allot-core
QT =
CONFIG -= qt
CONFIG += staticlib c++17 release

# Only src/ is on the include path.
INCLUDEPATH += $$PWD/../src

QMAKE_CXXFLAGS += -fno-exceptions -fno-rtti

# warnings.pri leaves Qt's include root out when this is set.
ALLOT_CORE = 1
include($$PWD/../hardening.pri)
include($$PWD/../warnings.pri)

# Objects go in folders that mirror the sources: domain/report.cpp and
# app/report.cpp would otherwise both build to report.o.
CONFIG += object_parallel_to_source

HEADERS += \
    $$PWD/../src/domain/contract.h \
    $$PWD/../src/domain/usage.h \
    $$PWD/../src/domain/usage_attribution.h \
    $$PWD/../src/domain/reading.h \
    $$PWD/../src/domain/provider.h \
    $$PWD/../src/domain/window.h \
    $$PWD/../src/domain/account.h \
    $$PWD/../src/domain/session.h \
    $$PWD/../src/domain/account_source.h \
    $$PWD/../src/domain/fit.h \
    $$PWD/../src/domain/report.h \
    $$PWD/../src/domain/week.h \
    $$PWD/../src/domain/week_report.h \
    $$PWD/../src/app/weekservice.h \
    $$PWD/../src/app/calibration.h \
    $$PWD/../src/domain/budgets.h \
    $$PWD/../src/domain/hub_policy.h \
    $$PWD/../src/domain/hub_store.h \
    $$PWD/../src/domain/limit_event.h \
    $$PWD/../src/domain/pools.h \
    $$PWD/../src/domain/dispatch.h \
    $$PWD/../src/domain/select.h \
    $$PWD/../src/domain/budget_store.h \
    $$PWD/../src/domain/outcome.h \
    $$PWD/../src/app/reportservice.h \
    $$PWD/../src/app/attribution.h \
    $$PWD/../src/app/readingservice.h \
    $$PWD/../src/app/budgetservice.h \
    $$PWD/../src/app/hubservice.h \
    $$PWD/../src/app/fleetviewservice.h \
    $$PWD/../src/domain/fleet.h \
    $$PWD/../src/app/fleetreports.h \
    $$PWD/../src/app/pushservice.h \
    $$PWD/../src/app/relayservice.h \
    $$PWD/../src/domain/cursor_store.h \
    $$PWD/../src/domain/push_outbox.h \
    $$PWD/../src/app/budgetrules.h \
    $$PWD/../src/app/budgethistory.h \
    $$PWD/../src/app/sessionservice.h \
    $$PWD/../src/app/syncservice.h \
    $$PWD/../src/app/seatservice.h \
    $$PWD/../src/app/projectkeys.h \
    $$PWD/../src/app/projectnames.h \
    $$PWD/../src/app/notificationservice.h \
    $$PWD/../src/domain/notifier.h \
    $$PWD/../src/domain/usage_source.h \
    $$PWD/../src/domain/clock.h \
    $$PWD/../src/domain/plan_source.h \
    $$PWD/../src/domain/usage_store.h \
    $$PWD/../src/domain/fit_cache.h \
    $$PWD/../src/domain/shares.h \
    $$PWD/../src/domain/notification_log.h \
    $$PWD/../src/domain/scan_ledger.h \
    $$PWD/../src/domain/integration.h \
    $$PWD/../src/domain/project_resolver.h \
    $$PWD/../src/domain/project_key_store.h \
    $$PWD/../src/domain/workspace_probe.h

SOURCES += \
    $$PWD/../src/domain/contract.cpp \
    $$PWD/../src/domain/usage.cpp \
    $$PWD/../src/domain/fit.cpp \
    $$PWD/../src/domain/account.cpp \
    $$PWD/../src/domain/report.cpp \
    $$PWD/../src/domain/week.cpp \
    $$PWD/../src/app/weekservice.cpp \
    $$PWD/../src/app/calibration.cpp \
    $$PWD/../src/domain/budgets.cpp \
    $$PWD/../src/domain/hub_policy.cpp \
    $$PWD/../src/domain/pools.cpp \
    $$PWD/../src/domain/dispatch.cpp \
    $$PWD/../src/domain/select.cpp \
    $$PWD/../src/app/reportservice.cpp \
    $$PWD/../src/app/attribution.cpp \
    $$PWD/../src/app/readingservice.cpp \
    $$PWD/../src/app/budgetservice.cpp \
    $$PWD/../src/app/hubservice.cpp \
    $$PWD/../src/app/fleetviewservice.cpp \
    $$PWD/../src/app/fleetreports.cpp \
    $$PWD/../src/app/pushservice.cpp \
    $$PWD/../src/app/relayservice.cpp \
    $$PWD/../src/app/budgetrules.cpp \
    $$PWD/../src/app/budgethistory.cpp \
    $$PWD/../src/app/sessionservice.cpp \
    $$PWD/../src/app/syncservice.cpp \
    $$PWD/../src/app/seatservice.cpp \
    $$PWD/../src/app/projectkeys.cpp \
    $$PWD/../src/app/projectnames.cpp \
    $$PWD/../src/app/notificationservice.cpp \
    $$PWD/../src/domain/integration.cpp
