QT += core gui qml quick quickcontrols2 sql concurrent network httpserver testlib
CONFIG += c++17 testcase
TARGET = allot_tests
TEMPLATE = app

include(../edges.pri)

# allot-push has no tests of its own: its parts are tested here.
include(../push/sources.pri)
HEADERS += $$PUSH_ONLY_HEADERS
SOURCES += allot_tests.cpp $$PUSH_ONLY_SOURCES
LIBS += -lcurl
include(../warnings.pri)
