# allot is four projects built in order: the core as a static library
# (core/core.pro: no Qt, -fno-exceptions -fno-rtti), and what links it: the app,
# allot-push (no Qt either) and the unit tests. The packages ship app/allot;
# push/allot-push is for agents in containers and VMs.

TEMPLATE = subdirs
SUBDIRS = core app push tests

core.subdir = core
app.subdir = app
push.subdir = push
tests.file = tests/allot_tests.pro

app.depends = core
push.depends = core
tests.depends = core
