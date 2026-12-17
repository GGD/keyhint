#include "desktopscanner.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusReply>
#include <QDBusVariant>
#include <QImage>
#include <QLocalSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>

#include "accessible.h"
#include "compositor.h"
#include "visual.h"

namespace {

// libatspi aborts the whole process when the accessibility bus has an
// address but nobody answers at it (a socket file left behind by a bus
// that is gone), so the door is tried before libatspi is let near it.
bool accessibilityBusAnswers() {
    const QDBusReply<QString> address = QDBusConnection::sessionBus().call(
        QDBusMessage::createMethodCall("org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress"), QDBus::Block, 500);
    if (!address.isValid() || address.value().isEmpty())
        return false;
    const auto path = QRegularExpression("unix:path=([^,;]+)").match(address.value());
    // Any other kind of address can't be tried from here; libatspi may.
    if (!path.hasMatch())
        return true;
    QLocalSocket socket;
    socket.connectToServer(path.captured(1));
    return socket.waitForConnected(500);
}

// A picture of part of the screen, by grim, which every wlroots-style
// compositor can serve. Null when it can't be had.
QImage capture(const QRect &area) {
    QProcess grim;
    grim.start("grim", {"-g", QString("%1,%2 %3x%4").arg(area.x()).arg(area.y()).arg(area.width()).arg(area.height()),
                        "-t", "ppm", "-"});
    if (!grim.waitForFinished(1500) || grim.exitCode() != 0)
        return {};
    return QImage::fromData(grim.readAllStandardOutput(), "PPM");
}

// What can be seen to click in `area`, a part of the screen `shot` shows
// from `origin` on, in layout coordinates. A bar is `dense`: its items sit
// closer together than a window's.
QList<QRect> seen(const QImage &shot, const QRect &origin, const QRect &area, bool dense) {
    if (shot.isNull() || origin.isEmpty())
        return {};
    // A scaled monitor's picture has more pixels than the layout has units.
    const double scale = double(shot.width()) / origin.width();
    const QRect local = area.intersected(origin).translated(-origin.topLeft());
    const QRect pixels(qRound(local.x() * scale), qRound(local.y() * scale), qRound(local.width() * scale),
                       qRound(local.height() * scale));
    QList<QRect> targets;
    for (const QRect &found : detectTargets(shot.copy(pixels), dense, scale)) {
        targets << QRect(qRound(found.x() / scale) + area.x(), qRound(found.y() / scale) + area.y(),
                         qRound(found.width() / scale), qRound(found.height() / scale));
    }
    return targets;
}

} // namespace

ScanResult DesktopScanner::scan(bool wantTargets, const QString &windowAddress) {
    ScanResult result;
    const FocusedWindow window = focusedWindow(windowAddress);
    result.monitor = window.monitor;
    if (window.valid)
        result.window = window.geometry;
    result.cursorKnown = window.cursorKnown;
    result.cursor = window.cursor;
    if (!wantTargets) {
        if (!window.valid)
            result.problem = ScanResult::NoWindow;
        return result;
    }

    // What the window says about itself is exact, so it comes first.
    AccessibleScan told;
    if (window.valid && accessibilityBusAnswers()) {
        // Qt only describes itself once something says it is listening,
        // and follows the switch live. It is the one a screen reader flips.
        QDBusMessage enable = QDBusMessage::createMethodCall("org.a11y.Bus", "/org/a11y/bus",
                                                             "org.freedesktop.DBus.Properties", "Set");
        enable << "org.a11y.Status" << "IsEnabled" << QVariant::fromValue(QDBusVariant(true));
        QDBusConnection::sessionBus().call(enable, QDBus::Block, 300);
        told = scanAccessibleWindow(window.pid, window.title, window.geometry.size());
    }
    QList<QRect> targets;
    for (const QRect &target : std::as_const(told.targets))
        targets << target.translated(window.geometry.topLeft());

    // The rest is found by looking. Bars never describe themselves, and
    // few windows describe all of themselves: a browser keeps its pages
    // back, a file manager its list, a terminal everything. So the window
    // is always looked at too, and what is seen is kept wherever the
    // window named nothing better.
    if (window.valid || !window.bars.isEmpty()) {
        const QRect origin = !window.monitor.isEmpty() ? window.monitor : window.geometry;
        const QImage shot = capture(origin);
        if (window.valid) {
            const QList<QRect> known = targets;
            for (const QRect &found : seen(shot, origin, window.geometry, false)) {
                const QRect near = found.adjusted(-4, -4, 4, 4);
                if (std::none_of(known.cbegin(), known.cend(), [&](const QRect &k) { return k.intersects(near); }))
                    targets << found;
            }
        }
        for (const QRect &bar : window.bars)
            targets += seen(shot, origin, bar, true);
    }

    result.targets = tidyTargets(targets);
    if (!window.valid && result.targets.isEmpty())
        result.problem = ScanResult::NoWindow;
    return result;
}

void DesktopScanner::start(bool wantTargets) {
    QThread *thread = QThread::create([this, wantTargets, window = m_window] {
        const ScanResult result = scan(wantTargets, window);
        QMetaObject::invokeMethod(this, [this, result] { emit finished(result); }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}
