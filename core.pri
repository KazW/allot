# The sources the app and the unit tests share: everything except what only
# the app runs (main, the CLI and its daemon, the window's backend). Both
# allot.pro and tests/allot_tests.pro include this file, so a new source is
# listed once.

INCLUDEPATH += $$PWD/src

# Objects go in folders that mirror the sources: domain/report.cpp and
# app/report.cpp would otherwise both build to report.o.
CONFIG += object_parallel_to_source

HEADERS += \
    $$PWD/src/infra/paths.h \
    $$PWD/src/infra/claude/accounts.h \
    $$PWD/src/infra/sqlite/store.h \
    $$PWD/src/domain/usage.h \
    $$PWD/src/domain/reading.h \
    $$PWD/src/domain/window.h \
    $$PWD/src/domain/account.h \
    $$PWD/src/domain/fit.h \
    $$PWD/src/domain/report.h \
    $$PWD/src/infra/claude/scanner.h \
    $$PWD/src/app/calibration.h \
    $$PWD/src/domain/budgets.h \
    $$PWD/src/app/report.h \
    $$PWD/src/infra/claude/readings.h \
    $$PWD/src/infra/claude/setup.h \
    $$PWD/src/mcp/mcpserver.h \
    $$PWD/src/cli/daemon.h \
    $$PWD/src/infra/omarchy/theme.h \
    $$PWD/src/infra/omarchy/translator.h

SOURCES += \
    $$PWD/src/infra/paths.cpp \
    $$PWD/src/infra/claude/accounts.cpp \
    $$PWD/src/infra/sqlite/store.cpp \
    $$PWD/src/domain/usage.cpp \
    $$PWD/src/domain/fit.cpp \
    $$PWD/src/domain/report.cpp \
    $$PWD/src/infra/claude/scanner.cpp \
    $$PWD/src/app/calibration.cpp \
    $$PWD/src/domain/budgets.cpp \
    $$PWD/src/app/report.cpp \
    $$PWD/src/infra/claude/readings.cpp \
    $$PWD/src/infra/claude/setup.cpp \
    $$PWD/src/mcp/mcpserver.cpp \
    $$PWD/src/cli/daemon.cpp \
    $$PWD/src/infra/omarchy/theme.cpp \
    $$PWD/src/infra/omarchy/translator.cpp

RESOURCES += $$PWD/src/resources.qrc
