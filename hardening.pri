# Cheap memory checks that stay on in release builds, so a heap or bounds bug
# fails close to its cause with a usable core dump (see issue #19). Included by
# core/core.pro and edges.pri, so the core library, the app, the tests and the
# packages all get them; .mise/tasks/lint/hardening checks that they reach the
# compiler.

# Qt's own assertions (out-of-range QList/QString access and the like), which
# a release build compiles out otherwise. Costs a compare per checked access.
DEFINES += QT_FORCE_ASSERTS

# libstdc++'s bounds and precondition checks (std::vector, std::string, ...).
# Costs a compare per checked access.
DEFINES += _GLIBCXX_ASSERTIONS

# Stack smashing and stack-clash checks: a canary per function with an array
# (a few percent at worst on such functions) and probes for large frames.
QMAKE_CXXFLAGS += -fstack-protector-strong -fstack-clash-protection

# Fixed-size copies in glibc abort on overflow. Level 3 needs optimisation;
# makepkg already defines the macro, so undefine it first.
QMAKE_CXXFLAGS += -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3

# Frame pointers make the stacks in a core dump walkable without debug info,
# for about 1% speed.
QMAKE_CXXFLAGS += -fno-omit-frame-pointer
