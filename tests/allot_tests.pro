QT += core gui qml quick quickcontrols2 sql concurrent testlib
CONFIG += c++17 testcase
TARGET = allot_tests
TEMPLATE = app

include(../edges.pri)

SOURCES += allot_tests.cpp
include(../warnings.pri)
