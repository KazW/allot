# The sources the app and the unit tests share: everything except what only
# the app runs (main, the CLI and its daemon, the window's backend). Both
# allot.pro and tests/allot_tests.pro include this file, so a new source is
# listed once.

INCLUDEPATH += $$PWD/src

include($$PWD/hardening.pri)

# Objects go in folders that mirror the sources: domain/report.cpp and
# app/report.cpp would otherwise both build to report.o.
CONFIG += object_parallel_to_source

HEADERS += \
    $$PWD/src/infra/paths.h \
    $$PWD/src/infra/agy/paths.h \
    $$PWD/src/infra/agy/models.h \
    $$PWD/src/infra/agy/projects.h \
    $$PWD/src/infra/agy/accounts.h \
    $$PWD/src/infra/agy/summaries.h \
    $$PWD/src/infra/agy/scanner.h \
    $$PWD/src/infra/agy/plan.h \
    $$PWD/src/infra/agy/setup.h \
    $$PWD/src/infra/agy/provider.h \
    $$PWD/src/infra/claude/paths.h \
    $$PWD/src/infra/claude/plan.h \
    $$PWD/src/infra/claude/accounts.h \
    $$PWD/src/infra/claude/models.h \
    $$PWD/src/infra/claude/provider.h \
    $$PWD/src/infra/sqlite/store.h \
    $$PWD/src/domain/contract.h \
    $$PWD/src/domain/usage.h \
    $$PWD/src/domain/reading.h \
    $$PWD/src/domain/provider.h \
    $$PWD/src/domain/window.h \
    $$PWD/src/domain/account.h \
    $$PWD/src/domain/session.h \
    $$PWD/src/infra/claude/hookinput.h \
    $$PWD/src/domain/account_source.h \
    $$PWD/src/domain/fit.h \
    $$PWD/src/domain/report.h \
    $$PWD/src/domain/week.h \
    $$PWD/src/domain/week_report.h \
    $$PWD/src/app/weekservice.h \
    $$PWD/src/infra/claude/scanner.h \
    $$PWD/src/app/calibration.h \
    $$PWD/src/domain/budgets.h \
    $$PWD/src/domain/budget_store.h \
    $$PWD/src/domain/outcome.h \
    $$PWD/src/infra/config/budgetfile.h \
    $$PWD/src/infra/config/budgetjson.h \
    $$PWD/src/app/reportservice.h \
    $$PWD/src/app/attribution.h \
    $$PWD/src/app/readingservice.h \
    $$PWD/src/app/budgetservice.h \
    $$PWD/src/app/budgetrules.h \
    $$PWD/src/app/budgethistory.h \
    $$PWD/src/app/sessionservice.h \
    $$PWD/src/app/syncservice.h \
    $$PWD/src/app/projectnames.h \
    $$PWD/src/app/notificationservice.h \
    $$PWD/src/domain/notifier.h \
    $$PWD/src/infra/notify/notifysend.h \
    $$PWD/src/infra/notify/notificationtext.h \
    $$PWD/src/domain/usage_source.h \
    $$PWD/src/domain/clock.h \
    $$PWD/src/domain/plan_source.h \
    $$PWD/src/domain/usage_store.h \
    $$PWD/src/domain/fit_cache.h \
    $$PWD/src/domain/shares.h \
    $$PWD/src/domain/notification_log.h \
    $$PWD/src/domain/scan_ledger.h \
    $$PWD/src/infra/time.h \
    $$PWD/src/infra/system/clock.h \
    $$PWD/src/infra/system/zone.h \
    $$PWD/src/domain/integration.h \
    $$PWD/src/domain/project_resolver.h \
    $$PWD/src/domain/workspace_probe.h \
    $$PWD/src/infra/workspace/gitworkspace.h \
    $$PWD/src/infra/claude/projects.h \
     \
    $$PWD/src/runtime.h \
    $$PWD/src/qtstd.h \
    $$PWD/src/qtjson.h \
    $$PWD/src/budgettext.h \
    $$PWD/src/rulingtext.h \
    $$PWD/src/reportjson.h \
    $$PWD/src/infra/claude/readings.h \
    $$PWD/src/infra/claude/setup.h \
    $$PWD/src/mcp/mcpserver.h \
    $$PWD/src/infra/omarchy/theme.h \
    $$PWD/src/infra/omarchy/translator.h

SOURCES += \
    $$PWD/src/infra/paths.cpp \
    $$PWD/src/infra/agy/paths.cpp \
    $$PWD/src/infra/agy/models.cpp \
    $$PWD/src/infra/agy/projects.cpp \
    $$PWD/src/infra/agy/accounts.cpp \
    $$PWD/src/infra/agy/summaries.cpp \
    $$PWD/src/infra/agy/scanner.cpp \
    $$PWD/src/infra/agy/plan.cpp \
    $$PWD/src/infra/agy/setup.cpp \
    $$PWD/src/infra/agy/provider.cpp \
    $$PWD/src/infra/claude/accounts.cpp \
    $$PWD/src/infra/claude/models.cpp \
    $$PWD/src/infra/claude/provider.cpp \
    $$PWD/src/infra/sqlite/store.cpp \
    $$PWD/src/domain/contract.cpp \
    $$PWD/src/domain/usage.cpp \
    $$PWD/src/domain/fit.cpp \
    $$PWD/src/domain/account.cpp \
    $$PWD/src/infra/claude/hookinput.cpp \
    $$PWD/src/domain/report.cpp \
    $$PWD/src/domain/week.cpp \
    $$PWD/src/app/weekservice.cpp \
    $$PWD/src/infra/claude/scanner.cpp \
    $$PWD/src/app/calibration.cpp \
    $$PWD/src/domain/budgets.cpp \
    $$PWD/src/infra/config/budgetfile.cpp \
    $$PWD/src/infra/config/budgetjson.cpp \
    $$PWD/src/app/reportservice.cpp \
    $$PWD/src/app/attribution.cpp \
    $$PWD/src/app/readingservice.cpp \
    $$PWD/src/app/budgetservice.cpp \
    $$PWD/src/app/budgetrules.cpp \
    $$PWD/src/app/budgethistory.cpp \
    $$PWD/src/app/sessionservice.cpp \
    $$PWD/src/app/syncservice.cpp \
    $$PWD/src/app/projectnames.cpp \
    $$PWD/src/app/notificationservice.cpp \
    $$PWD/src/infra/notify/notifysend.cpp \
    $$PWD/src/infra/notify/notificationtext.cpp \
    $$PWD/src/infra/time.cpp \
    $$PWD/src/infra/system/clock.cpp \
    $$PWD/src/infra/system/zone.cpp \
    $$PWD/src/infra/workspace/gitworkspace.cpp \
    $$PWD/src/infra/claude/projects.cpp \
    $$PWD/src/infra/claude/plan.cpp \
    $$PWD/src/infra/claude/paths.cpp \
    $$PWD/src/domain/integration.cpp \
    $$PWD/src/reportjson.cpp \
    $$PWD/src/rulingtext.cpp \
    $$PWD/src/runtime.cpp \
    $$PWD/src/infra/claude/readings.cpp \
    $$PWD/src/infra/claude/setup.cpp \
    $$PWD/src/mcp/mcpserver.cpp \
    $$PWD/src/infra/omarchy/theme.cpp \
    $$PWD/src/infra/omarchy/translator.cpp

RESOURCES += $$PWD/src/resources.qrc
