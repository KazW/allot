// allot – each project's share of your Claude plan, and a budget for it.

#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>

#include "backend.h"
#include "cli.h"
#include "theme.h"
#include "translator.h"

// The release tag, without its "v"; the build writes it into version.h.
#include "version.h"
static const char *Version = ALLOT_VERSION;

int main(int argc, char *argv[]) {
    QStringList args;
    for (int i = 1; i < argc; ++i)
        args << QString::fromLocal8Bit(argv[i]);

    // The hook, status line, MCP server, and daemon run on every prompt or
    // in the background: no display, no GUI start-up cost.
    if (Cli::handles(args)) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("allot");
        app.setApplicationVersion(Version);
        Translator translator;
        app.installTranslator(&translator);
        return Cli::run(args);
    }
    if (!args.isEmpty() && args.first() != "open") {
        QCoreApplication app(argc, argv);
        app.setApplicationVersion(Version);
        return Cli::run(args);  // Unknown command: prints usage, exits 1.
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("allot");
    app.setApplicationVersion(Version);

    // Matches the window to allot.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon.
    app.setDesktopFileName("allot");
    app.setWindowIcon(QIcon::fromTheme("allot"));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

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

    return app.exec();
}
