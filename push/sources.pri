# What allot-push is made of besides the core and its main: the adapters that
# need no Qt. The desktop app has most of them too (edges.pri); the tests take
# the rest from here. The headless allot shares the libcurl ones
# (headless/headless.pro).

PUSH_ONLY_HEADERS = \
    $$PWD/../src/infra/curl/hubaccess.h \
    $$PWD/../src/infra/curl/hubclient.h \
    $$PWD/../src/infra/curl/transfer.h \
    $$PWD/../src/infra/plain/gitorigin.h \
    $$PWD/../src/infra/plain/pushstate.h \
    $$PWD/../src/push/config.h \
    $$PWD/../src/runtime.push.h

PUSH_ONLY_SOURCES = \
    $$PWD/../src/infra/curl/hubaccess.cpp \
    $$PWD/../src/infra/curl/hubclient.cpp \
    $$PWD/../src/infra/curl/transfer.cpp \
    $$PWD/../src/infra/plain/gitorigin.cpp \
    $$PWD/../src/infra/plain/pushstate.cpp \
    $$PWD/../src/push/config.cpp \
    $$PWD/../src/runtime.push.cpp
