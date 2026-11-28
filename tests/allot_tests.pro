QT += core gui qml quick quickcontrols2 sql concurrent testlib
CONFIG += c++17 testcase
TARGET = allot_tests
TEMPLATE = app

INCLUDEPATH += ../src

HEADERS += ../src/paths.h ../src/accounts.h ../src/store.h ../src/usage.h ../src/scanner.h ../src/calibration.h \
    ../src/budgets.h ../src/report.h ../src/readings.h ../src/claudesetup.h ../src/mcpserver.h \
    ../src/theme.h ../src/translator.h ../src/daemon.h
SOURCES += allot_tests.cpp ../src/paths.cpp ../src/accounts.cpp ../src/store.cpp ../src/usage.cpp ../src/scanner.cpp \
    ../src/calibration.cpp ../src/budgets.cpp ../src/report.cpp ../src/readings.cpp \
    ../src/claudesetup.cpp ../src/mcpserver.cpp ../src/theme.cpp ../src/translator.cpp ../src/daemon.cpp
RESOURCES += ../src/resources.qrc
include(../warnings.pri)
