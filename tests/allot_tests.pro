QT += core gui qml quick quickcontrols2 sql concurrent network httpserver testlib
CONFIG += c++17 testcase
TARGET = allot_tests
TEMPLATE = app

include(../edges.pri)

# allot-push and the headless allot have no tests of their own: their parts
# are tested here.
include(../push/sources.pri)
include(../headless/sources.pri)
HEADERS += $$PUSH_ONLY_HEADERS $$HEADLESS_ONLY_HEADERS
SOURCES += allot_tests.cpp $$PUSH_ONLY_SOURCES $$HEADLESS_ONLY_SOURCES
LIBS += -lcurl
include(../warnings.pri)
