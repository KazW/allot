# allot is five projects built in order: the core as a static library
# (core/core.pro: no Qt, -fno-exceptions -fno-rtti), and what links it: the app,
# allot-push and the headless allot (no Qt either) and the unit tests. The
# packages ship app/allot; push/allot-push and headless/allot are for agents in
# containers and VMs (the GitHub release carries them).

TEMPLATE = subdirs
SUBDIRS = core app push headless tests

core.subdir = core
app.subdir = app
push.subdir = push
headless.subdir = headless
tests.file = tests/allot_tests.pro

app.depends = core
push.depends = core
headless.depends = core
tests.depends = core
