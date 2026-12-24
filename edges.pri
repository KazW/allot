# The edge sources the app and the unit tests share: everything except what
# only the app runs (main, the CLI and its daemon, the window's backend), and
# except the core (src/domain, src/app), which core/core.pro builds as the
# allot-core static library. Both app/app.pro and tests/allot_tests.pro include
# this file, so a new source is listed once.

INCLUDEPATH += $$PWD/src

include($$PWD/hardening.pri)

# The core library, built first (allot.pro orders it). This file is included
# from app/app.pro and tests/allot_tests.pro, so $$OUT_PWD/../core is the
# library's build directory next to theirs.
LIBS += -L$$OUT_PWD/../core -lallot-core
# OpenSSL's own, for what Qt's TLS has no call for: whether a key is a certificate's,
# and verifying OIDC tokens with an issuer's keys.
LIBS += -lcrypto
PRE_TARGETDEPS += $$OUT_PWD/../core/liballot-core.a

# Objects go in folders that mirror the sources: domain/report.cpp and
# app/report.cpp would otherwise both build to report.o.
CONFIG += object_parallel_to_source

HEADERS += \
    $$PWD/src/infra/paths.h \
    $$PWD/src/infra/agy/paths.h \
    $$PWD/src/infra/agy/models.h \
    $$PWD/src/infra/agy/projects.h \
    $$PWD/src/infra/agy/accounts.h \
    $$PWD/src/infra/agy/summaries.h \
    $$PWD/src/infra/agy/scanner.h \
    $$PWD/src/infra/chatgpt/scanner.h \
    $$PWD/src/infra/plain/gitorigin.h \
    $$PWD/src/infra/agy/workspaces.h \
    $$PWD/src/infra/plain/filelock.h \
    $$PWD/src/infra/plain/files.h \
    $$PWD/src/infra/plain/hubwire.h \
    $$PWD/src/infra/plain/isotime.h \
    $$PWD/src/infra/plain/json.h \
    $$PWD/src/infra/plain/lines.h \
    $$PWD/src/infra/plain/huburl.h \
    $$PWD/src/infra/plain/text.h \
    $$PWD/src/infra/agy/plan.h \
    $$PWD/src/infra/agy/jsonfile.h \
    $$PWD/src/infra/agy/hook.h \
    $$PWD/src/infra/agy/setup.h \
    $$PWD/src/infra/agy/provider.h \
    $$PWD/src/infra/claude/paths.h \
    $$PWD/src/infra/claude/plan.h \
    $$PWD/src/infra/claude/accounts.h \
    $$PWD/src/infra/claude/models.h \
    $$PWD/src/infra/claude/provider.h \
    $$PWD/src/infra/sqlite/budgetsettings.h \
    $$PWD/src/infra/sqlite/store.h \
    $$PWD/src/infra/claude/hookinput.h \
    $$PWD/src/infra/claude/scanner.h \
    $$PWD/src/infra/config/budgetfile.h \
    $$PWD/src/infra/config/budgetjson.h \
    $$PWD/src/infra/notify/notifysend.h \
    $$PWD/src/infra/notify/notificationtext.h \
    $$PWD/src/infra/time.h \
    $$PWD/src/infra/system/clock.h \
    $$PWD/src/infra/system/zone.h \
    $$PWD/src/infra/workspace/gitworkspace.h \
    $$PWD/src/infra/claude/projects.h \
     \
    $$PWD/src/runtime.h \
    $$PWD/src/hubruntime.h \
    $$PWD/src/infra/http/hubauth.h \
    $$PWD/src/infra/http/hubclient.h \
    $$PWD/src/infra/http/tlsfiles.h \
    $$PWD/src/infra/http/fleetcache.h \
    $$PWD/src/infra/http/hubjson.h \
    $$PWD/src/infra/http/hubkeys.h \
    $$PWD/src/infra/http/hubpolicy.h \
    $$PWD/src/infra/http/tokencaps.h \
    $$PWD/src/infra/http/hubmetrics.h \
    $$PWD/src/infra/http/hubserver.h \
    $$PWD/src/infra/http/oidcverifier.h \
    $$PWD/src/infra/sqlite/hubstore.h \
    $$PWD/src/qtstd.h \
    $$PWD/src/qtjson.h \
    $$PWD/src/setuptext.h \
    $$PWD/src/budgettext.h \
    $$PWD/src/rulingtext.h \
    $$PWD/src/skilltext.h \
    $$PWD/src/reportjson.h \
    $$PWD/src/infra/claude/readings.h \
    $$PWD/src/infra/claude/setup.h \
    $$PWD/src/mcp/mcpserver.h \
    $$PWD/src/infra/omarchy/theme.h \
    $$PWD/src/infra/omarchy/translator.h

SOURCES += \
    $$PWD/src/infra/paths.cpp \
    $$PWD/src/infra/agy/paths.cpp \
    $$PWD/src/infra/agy/models.cpp \
    $$PWD/src/infra/plain/filelock.cpp \
    $$PWD/src/infra/plain/files.cpp \
    $$PWD/src/infra/plain/hubwire.cpp \
    $$PWD/src/infra/plain/isotime.cpp \
    $$PWD/src/infra/plain/json.cpp \
    $$PWD/src/infra/plain/lines.cpp \
    $$PWD/src/infra/agy/projects.cpp \
    $$PWD/src/infra/agy/accounts.cpp \
    $$PWD/src/infra/agy/summaries.cpp \
    $$PWD/src/infra/agy/scanner.cpp \
    $$PWD/src/infra/chatgpt/scanner.cpp \
    $$PWD/src/infra/plain/gitorigin.cpp \
    $$PWD/src/infra/agy/plan.cpp \
    $$PWD/src/infra/agy/jsonfile.cpp \
    $$PWD/src/infra/agy/hook.cpp \
    $$PWD/src/infra/agy/setup.cpp \
    $$PWD/src/infra/agy/provider.cpp \
    $$PWD/src/infra/claude/accounts.cpp \
    $$PWD/src/infra/claude/models.cpp \
    $$PWD/src/infra/claude/provider.cpp \
    $$PWD/src/infra/sqlite/budgetsettings.cpp \
    $$PWD/src/infra/sqlite/store.cpp \
    $$PWD/src/infra/claude/hookinput.cpp \
    $$PWD/src/infra/claude/scanner.cpp \
    $$PWD/src/infra/config/budgetfile.cpp \
    $$PWD/src/infra/config/budgetjson.cpp \
    $$PWD/src/infra/notify/notifysend.cpp \
    $$PWD/src/infra/notify/notificationtext.cpp \
    $$PWD/src/infra/time.cpp \
    $$PWD/src/infra/system/clock.cpp \
    $$PWD/src/infra/system/zone.cpp \
    $$PWD/src/infra/workspace/gitworkspace.cpp \
    $$PWD/src/infra/claude/projects.cpp \
    $$PWD/src/infra/claude/plan.cpp \
    $$PWD/src/infra/claude/paths.cpp \
    $$PWD/src/reportjson.cpp \
    $$PWD/src/rulingtext.cpp \
    $$PWD/src/skilltext.cpp \
    $$PWD/src/runtime.cpp \
    $$PWD/src/hubruntime.cpp \
    $$PWD/src/infra/http/hubauth.cpp \
    $$PWD/src/infra/http/hubclient.cpp \
    $$PWD/src/infra/http/tlsfiles.cpp \
    $$PWD/src/infra/http/fleetcache.cpp \
    $$PWD/src/infra/http/hubjson.cpp \
    $$PWD/src/infra/http/hubkeys.cpp \
    $$PWD/src/infra/http/hubpolicy.cpp \
    $$PWD/src/infra/http/tokencaps.cpp \
    $$PWD/src/infra/http/hubmetrics.cpp \
    $$PWD/src/infra/http/hubserver.cpp \
    $$PWD/src/infra/http/oidcverifier.cpp \
    $$PWD/src/infra/sqlite/hubstore.cpp \
    $$PWD/src/infra/claude/readings.cpp \
    $$PWD/src/infra/claude/setup.cpp \
    $$PWD/src/mcp/mcpserver.cpp \
    $$PWD/src/infra/omarchy/theme.cpp \
    $$PWD/src/infra/omarchy/translator.cpp

RESOURCES += $$PWD/src/resources.qrc
