# Compiler warnings for allot's own sources (the core, the app and the tests).

# qmake passes Qt's include directories with -I, so the warnings in Qt's own
# headers would count as ours. Making Qt's include root a system directory
# (-isystem) quiets them, and moc and rcc output only trips warnings that come
# from those headers.
# The core has no Qt include path at all (ALLOT_CORE, set by core.pro).
!equals(ALLOT_CORE, 1): QMAKE_CXXFLAGS += -isystem $$[QT_INSTALL_HEADERS]

QMAKE_CXXFLAGS += -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion \
    -Wold-style-cast -Wnon-virtual-dtor -Woverloaded-virtual -Wcast-align \
    -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough

# CI and `mise run lint` fail on any warning (ALLOT_WERROR=1). The package
# builds don't: a newer GCC that adds a warning must not break an install.
equals(ALLOT_WERROR, 1): QMAKE_CXXFLAGS += -Werror
