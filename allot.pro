QT += core gui qml quick quickcontrols2 sql concurrent

CONFIG += c++17 release
TARGET = allot
TEMPLATE = app

HEADERS += \
    src/paths.h \
    src/accounts.h \
    src/store.h \
    src/usage.h \
    src/scanner.h \
    src/calibration.h \
    src/budgets.h \
    src/report.h \
    src/readings.h \
    src/claudesetup.h \
    src/mcpserver.h \
    src/daemon.h \
    src/cli.h \
    src/backend.h \
    src/theme.h \
    src/translator.h

SOURCES += \
    src/main.cpp \
    src/paths.cpp \
    src/accounts.cpp \
    src/store.cpp \
    src/usage.cpp \
    src/scanner.cpp \
    src/calibration.cpp \
    src/budgets.cpp \
    src/report.cpp \
    src/readings.cpp \
    src/claudesetup.cpp \
    src/mcpserver.cpp \
    src/daemon.cpp \
    src/cli.cpp \
    src/backend.cpp \
    src/theme.cpp \
    src/translator.cpp

RESOURCES += src/resources.qrc
