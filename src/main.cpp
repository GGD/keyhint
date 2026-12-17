// keyhint — click and scroll any window from the keyboard.

#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QProcess>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QScreen>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <LayerShellQt/Window>

#include <QPainter>

#include <QStandardPaths>
#include "setup.h"
#include "accessible.h"
#include "backend.h"
#include "reading.h"
#include "visual.h"
#include "demoscanner.h"
#include "desktopscanner.h"
#include "theme.h"
#include "translator.h"
#include "waylandpointer.h"

namespace {

const char *kUsage = "Usage: keyhint [hint | grid | scroll | targets [--json] [--window <address>] | preview <file.png> | check | setup]\n"
                     "\n"
                     "  hint     Label what can be clicked in the focused window (the default)\n"
                     "  grid     Label a grid over the focused window, to reach any point in it\n"
                     "  scroll   Scroll the focused window with j k h l d u g G\n"
                     "  targets  Print what hint would label, without showing anything\n"
                     "  preview <file.png> [--window <address>]\n"
                     "           Save a picture of the screen with the hints drawn on it\n"
                     "  check    Say what keyhint has to work with, and how the focused window describes itself\n"
                     "  setup    Add the key bindings to your Hyprland, Omarchy, or sway config\n";

// What `hint` would label, for scripts and for finding out why an
// application shows no hints. Needs no display.
int printTargets(bool json, const QString &address) {
    const ScanResult result = DesktopScanner::scan(true, address);
    QTextStream out(stdout), err(stderr);
    if (result.problem == ScanResult::NoWindow) {
        err << "keyhint: no window is focused\n";
        return 1;
    }
    const auto box = [](const QRect &rect) {
        return QJsonObject{{"x", rect.x()}, {"y", rect.y()}, {"width", rect.width()}, {"height", rect.height()}};
    };
    if (json) {
        QJsonArray targets;
        for (const QRect &target : result.targets)
            targets << box(target);
        out << QJsonDocument(QJsonObject{{"window", box(result.window)}, {"targets", targets}}).toJson();
    } else {
        for (const QRect &target : result.targets)
            out << target.x() << ' ' << target.y() << ' ' << target.width() << ' ' << target.height() << '\n';
    }
    return 0;
}

} // namespace

int main(int argc, char *argv[]) {
    // Commands that show nothing are answered before Qt looks for a display.
    const QStringList arguments(argv + 1, argv + argc);
    const QString command = arguments.value(0, "hint");
    if (command == "--help" || command == "-h") {
        fputs(kUsage, stdout);
        return 0;
    }
    if (command == "--version") {
        puts("keyhint 0.1.0");
        return 0;
    }
    if (command == "setup") {
        QCoreApplication app(argc, argv);
        // Hyprland starts programs with its own PATH, which may not have
        // ~/.local/bin in it, so a copy installed there is named in full.
        const QString self = QCoreApplication::applicationFilePath();
        const QString program = self.startsWith("/usr/") ? QString("keyhint") : self;
        const SetupResult result = setUpBindings(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation),
                                                 program, qEnvironmentVariableIsSet("SWAYSOCK")
                                                              && !qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE"));
        for (const QString &line : result.lines)
            puts(qPrintable(line));
        return result.file.isEmpty() ? 1 : 0;
    }
    if (command == "check") {
        QCoreApplication app(argc, argv);
        const qsizetype window = arguments.indexOf("--window");
        for (const QString &line : DesktopScanner::check(window >= 0 ? arguments.value(window + 1) : QString()))
            puts(qPrintable(line));
        return 0;
    }
    if (command == "targets") {
        QCoreApplication app(argc, argv);
        const qsizetype window = arguments.indexOf("--window");
        return printTargets(arguments.contains("--json"), window >= 0 ? arguments.value(window + 1) : QString());
    }
    if (command == "detect" && arguments.size() == 3) {
        // For tuning the detector: boxes drawn on a picture of a screen.
        QGuiApplication app(argc, argv);
        QImage image(arguments.at(1));
        QList<QRect> sentences;
        QList<QRect> all = detectTargets(image, false, 1, &sentences);
        all += writtenLinks(image, sentences);
        const QList<QRect> found = tidyTargets(all);
        image = image.convertToFormat(QImage::Format_RGB32);
        QPainter painter(&image);
        painter.setPen(QPen(Qt::red, 1));
        for (const QRect &rect : found)
            painter.drawRect(rect);
        painter.end();
        printf("%lld targets\n", static_cast<long long>(found.size()));
        return image.save(arguments.at(2)) ? 0 : 1;
    }
    // `preview` draws the hints on a picture of the screen and saves it,
    // touching nothing: for seeing what a window would get, and for reports.
    const bool preview = command == "preview" && arguments.size() >= 2;
    if (preview)
        qputenv("QT_QPA_PLATFORM", "offscreen");
    if (command != "hint" && command != "grid" && command != "scroll" && !preview) {
        fputs(kUsage, stderr);
        return 1;
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("keyhint");
    app.setApplicationVersion("0.1.0");
    app.setDesktopFileName("keyhint");
    qRegisterMetaType<ScanResult>();

    // The key that brought the overlay up also takes it away: a second
    // keyhint finds the first listening, which ends it, and leaves.
    const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
    const bool demo = !shot.isEmpty();
    QLocalServer running;
    if (!demo && !preview) {
        const QString name = qEnvironmentVariable("XDG_RUNTIME_DIR", "/tmp") + "/keyhint.sock";
        QLocalSocket other;
        other.connectToServer(name);
        if (other.waitForConnected(200))
            return 0;
        // Nobody answered, so a file there is left over from a crash.
        QLocalServer::removeServer(name);
        running.listen(name);
        QObject::connect(&running, &QLocalServer::newConnection, &app, &QCoreApplication::quit);
    }

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);
    Theme theme;

    // `omarchy agent look app` draws the overlay offscreen, where there is
    // no desktop to scan, so it gets a made-up window.
    std::unique_ptr<Scanner> scanner;
    std::unique_ptr<Pointer> pointer;
    if (demo) {
        scanner = std::make_unique<DemoScanner>();
        pointer = std::make_unique<DemoPointer>();
    } else if (preview) {
        auto desktop = std::make_unique<DesktopScanner>();
        const qsizetype window = arguments.indexOf("--window");
        if (window >= 0)
            desktop->setWindow(arguments.value(window + 1));
        scanner = std::move(desktop);
        pointer = std::make_unique<DemoPointer>();
    } else {
        scanner = std::make_unique<DesktopScanner>();
        pointer = std::make_unique<WaylandPointer>();
    }
    // A problem stays up for the preview to catch; nothing times out there.
    Backend backend(command == "scroll" ? Backend::Scroll : command == "grid" ? Backend::Grid : Backend::Hint,
                    scanner.get(), pointer.get());

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("demo", demo);
    QString backdrop;
    if (preview) {
        backdrop = QDir::temp().filePath(QString("keyhint-preview-%1.png").arg(QCoreApplication::applicationPid()));
        QProcess::execute("grim", {backdrop});
    }
    engine.rootContext()->setContextProperty("backdrop", preview ? QUrl::fromLocalFile(backdrop).toString() : QString());
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    if (!window)
        return 1;

    QObject::connect(&backend, &Backend::ready, window, [&](const QRect &focused) {
        // The overlay covers the screen the focused window is on.
        QScreen *screen = focused.isEmpty() ? nullptr : QGuiApplication::screenAt(focused.center());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        backend.setScreen(demo ? QRect() : preview ? focused : screen->geometry());
        if (preview) {
            window->resize(focused.size());
            QTimer::singleShot(400, window, [&, window] {
                const bool saved = window->grabWindow().save(arguments.at(1));
                QFile::remove(backdrop);
                QCoreApplication::exit(saved ? 0 : 1);
            });
        }
        window->setScreen(screen);
        if (QGuiApplication::platformName() == "wayland") {
            // Above everything, with the keyboard to itself until it closes.
            auto *layer = LayerShellQt::Window::get(window);
            layer->setScreen(screen);
            layer->setLayer(LayerShellQt::Window::LayerOverlay);
            layer->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom
                                                            | LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight));
            layer->setExclusiveZone(-1);
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityExclusive);
            layer->setScope("keyhint");
        }
        window->show();
    });
    // Destroying the surface, rather than hiding it, puts the request on
    // the wire ahead of the click that follows.
    // The offscreen look and the preview end by saving their picture, never
    // by a key: a look that quit early would be started again on the real
    // screen by the tool that asked for it.
    if (!demo && !preview) {
        QObject::connect(&backend, &Backend::dismiss, window, &QWindow::destroy);
        QObject::connect(&backend, &Backend::finished, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    }

    if (demo) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        // The keys to type, as the look's --keys gives them.
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&backend, sequence = QKeySequence(keys[i])] {
                if (!sequence.isEmpty())
                    backend.key(sequence[0].key(), QString(), sequence[0].keyboardModifiers());
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [window, shot] {
            window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    backend.start();
    return app.exec();
}
