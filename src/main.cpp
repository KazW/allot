// allot – each project's share of your Claude plan, and a budget for it.

#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>

#include "ui/backend.h"
#include "cli/cli.h"
#include "infra/omarchy/theme.h"
#include "infra/omarchy/translator.h"

// The release tag, without its "v"; the build writes it into version.h.
#include "version.h"
namespace {
constexpr const char *Version = ALLOT_VERSION;
}

int main(int argc, char *argv[]) {
    QStringList args;
    for (int i = 1; i < argc; ++i)
        args << QString::fromLocal8Bit(
            argv[i]);  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): argv is a C array.

    // The hook, status line, MCP server, and daemon run on every prompt or
    // in the background: no display, no GUI start-up cost.
    if (Cli::handles(args)) {
        const QCoreApplication app(argc, argv);
        QCoreApplication::setApplicationName("allot");
        QCoreApplication::setApplicationVersion(Version);
        Translator translator;
        QCoreApplication::installTranslator(&translator);
        return Cli::run(args);
    }
    if (!args.isEmpty() && args.first() != "open") {
        const QCoreApplication app(argc, argv);
        QCoreApplication::setApplicationVersion(Version);
        return Cli::run(args);  // Unknown command: prints usage, exits 1.
    }

    const QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("allot");
    QGuiApplication::setApplicationVersion(Version);

    // Matches the window to allot.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon.
    QGuiApplication::setDesktopFileName("allot");
    QGuiApplication::setWindowIcon(QIcon::fromTheme("allot"));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    QGuiApplication::installTranslator(&translator);

    Theme theme;
    Backend backend;

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    return QGuiApplication::exec();
}
