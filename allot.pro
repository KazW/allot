# allot is three projects built in order: the core as a static library
# (core/core.pro: no Qt, -fno-exceptions -fno-rtti), the app that links it, and the
# unit tests that link it too. One binary ships: app/allot.

TEMPLATE = subdirs
SUBDIRS = core app tests

core.subdir = core
app.subdir = app
tests.file = tests/allot_tests.pro

app.depends = core
tests.depends = core
