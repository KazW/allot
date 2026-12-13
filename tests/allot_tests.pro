QT += core gui qml quick quickcontrols2 sql concurrent testlib
CONFIG += c++17 testcase
TARGET = allot_tests
TEMPLATE = app

include(../edges.pri)

# Where the recorded history of golden.h is kept, from wherever the tests run.
DEFINES += ALLOT_TESTS_DIR=\\\"$$PWD\\\"

SOURCES += allot_tests.cpp
include(../warnings.pri)
