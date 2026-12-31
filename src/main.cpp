// allot – each project's share of your coding agent's plan, and a budget for it.

#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <new>
#include <optional>

#include "cli/cli.h"
#include "infra/omarchy/theme.h"
#include "infra/omarchy/translator.h"
#include "runtime.h"
#include "ui/backend.h"
#include "version.h"

// The release tag, without its "v"; the build writes it into version.h.
namespace {
constexpr const char *Version = ALLOT_VERSION;
}

namespace {

// The command-line commands run without a window; nothing if `args` asks for it.
std::optional<int> runCli(int argc, char **argv, const QStringList &args) {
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
    return std::nullopt;
}

// Runs `then` once no report is being read and what was read has had time to be drawn;
// after 15 seconds of reading it gives up, and the capture fails.
void whenRead(const Backend &backend, const std::function<void()> &then, int polls = 0) {
    constexpr int PollMs = 250;
    constexpr int MaxPolls = 60;
    if (!backend.busy())
        QTimer::singleShot(2 * PollMs, &backend, then);
    else if (polls >= MaxPolls)
        QCoreApplication::exit(1);
    else
        QTimer::singleShot(PollMs, &backend, [&backend, then, polls] { whenRead(backend, then, polls + 1); });
}

void saveScreenshot(QQuickWindow *window) {
    QSaveFile file(qEnvironmentVariable("ALLOT_SCREENSHOT"));
    bool saved = window != nullptr && file.open(QIODevice::WriteOnly);
    saved = saved && window->grabWindow().save(&file, "PNG");
    saved = saved && file.commit();
    QCoreApplication::exit(saved ? 0 : 1);
}

// Chooses that account (what a click on its tab does), then creates the file
// ALLOT_SCREENSHOT_CLICKED names, so a test knows the click has happened.
void clickAccount(Backend &backend, const QString &account) {
    backend.setAccount(account);
    const QString clicked = qEnvironmentVariable("ALLOT_SCREENSHOT_CLICKED");
    if (clicked.isEmpty())
        return;
    QSaveFile file(clicked);
    if (!file.open(QIODevice::WriteOnly) || !file.commit())
        QCoreApplication::exit(1);
}

// `mise run sandbox:window` sets ALLOT_SCREENSHOT=<file>: once the window
// has settled, save a picture of it and quit. Normal runs never set it.
void scheduleScreenshot(const QQmlApplicationEngine &engine, Backend &backend) {
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    // ALLOT_SCREENSHOT_WEEK=N also steps back N weeks first, a step every
    // 1.5 seconds so each one's report has arrived before the next.
    const auto weeksThenSave = [&backend, window] {
        const int weeksBack = qEnvironmentVariableIntValue("ALLOT_SCREENSHOT_WEEK");
        for (int step = 1; step <= weeksBack; ++step)
            QTimer::singleShot(1500 * step, &backend, [&backend] { backend.earlierWeek(); });
        QTimer::singleShot(1500 * (2 + weeksBack), &backend, [&backend, window] {
            // ALLOT_SCREENSHOT_BUSY=1 shows the window while it still reads, and fails if it no longer does.
            if (!qEnvironmentVariableIsSet("ALLOT_SCREENSHOT_BUSY"))
                whenRead(backend, [window] { saveScreenshot(window); });
            else if (backend.busy())
                saveScreenshot(window);
            else
                QCoreApplication::exit(1);
        });
    };
    // ALLOT_SCREENSHOT_PROVIDER=ID shows that provider first (what P does), before any week steps.
    const QString provider = qEnvironmentVariable("ALLOT_SCREENSHOT_PROVIDER");
    // ALLOT_SCREENSHOT_SCOPE=fleet or local switches to that scope first (what F does), or reads it again if shown.
    const QString scope = qEnvironmentVariable("ALLOT_SCREENSHOT_SCOPE");
    // ALLOT_SCREENSHOT_ACCOUNT=ID clicks that account while the window still reads, after any switch above.
    const QString account = qEnvironmentVariable("ALLOT_SCREENSHOT_ACCOUNT");
    if (provider.isEmpty() && scope.isEmpty()) {
        if (!account.isEmpty())
            QTimer::singleShot(std::chrono::milliseconds{500}, &backend,
                               [&backend, account] { clickAccount(backend, account); });
        weeksThenSave();
        return;
    }
    const auto switchFirst = [&backend, provider, scope, account, weeksThenSave] {
        if (!provider.isEmpty())
            backend.selectProvider(provider);
        if (!scope.isEmpty() && backend.scope() == scope)
            backend.refresh();
        else if (!scope.isEmpty())
            backend.setScope(scope);
        if (!account.isEmpty())
            clickAccount(backend, account);
        weeksThenSave();
    };
    QTimer::singleShot(std::chrono::milliseconds{1500}, &backend,
                       [&backend, switchFirst] { whenRead(backend, switchFirst); });
}

}  // namespace

int main(int argc, char *argv[]) {
    // Allocation failure aborts here, so bad_alloc never unwinds through the
    // core's frames (docs/code-standards.md, section 3).
    std::set_new_handler([] { std::abort(); });

    QStringList args;
    args.reserve(argc);
    for (int i = 1; i < argc; ++i)
        args << QString::fromLocal8Bit(
            argv[i]);  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): argv is a C array.

    if (const std::optional<int> code = runCli(argc, argv, args))
        return *code;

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
    // `allot open --provider ID` (the bar's click) shows that provider; an unknown id is the default.
    const qsizetype providerAt = args.indexOf("--provider");
    const QString wanted = providerAt >= 0 ? args.value(providerAt + 1) : QString();
    Backend backend(Runtime::knows(wanted) ? wanted : QString());

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    if (qEnvironmentVariableIsSet("ALLOT_SCREENSHOT"))
        scheduleScreenshot(engine, backend);

    return QGuiApplication::exec();
}
