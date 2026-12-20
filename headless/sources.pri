# What the headless allot is made of besides the core, its main and the
# adapters it shares with allot-push (push/sources.pri): the tests take these
# from here.

HEADLESS_ONLY_HEADERS = \
    $$PWD/../src/headless/cli.h \
    $$PWD/../src/headless/config.h \
    $$PWD/../src/headless/skills.h \
    $$PWD/../src/headless/text.h \
    $$PWD/../src/infra/curl/fleetclient.h \
    $$PWD/../src/runtime.headless.h

HEADLESS_ONLY_SOURCES = \
    $$PWD/../src/headless/cli.cpp \
    $$PWD/../src/headless/config.cpp \
    $$PWD/../src/headless/skills.cpp \
    $$PWD/../src/headless/skilltexts.cpp \
    $$PWD/../src/headless/text.cpp \
    $$PWD/../src/infra/curl/fleetclient.cpp \
    $$PWD/../src/runtime.headless.cpp
