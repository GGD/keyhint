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
#include <QStandardPaths>
#include <QThread>

#include "accessible.h"
#include "compositor.h"
#include "reading.h"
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

// A picture of one window by itself, whatever covers it or wherever it is.
QImage captureWindow(const QString &handle) {
    QProcess grim;
    grim.start("grim", {"-T", handle, "-t", "ppm", "-"});
    if (!grim.waitForFinished(1500) || grim.exitCode() != 0)
        return {};
    return QImage::fromData(grim.readAllStandardOutput(), "PPM");
}

// How many written links are waited for after the hints are up: each has
// a label kept back for it.
constexpr int kMostRead = 12;

// What can be seen to click in `area`, a part of the screen `shot` shows
// from `origin` on, in layout coordinates. A bar is `dense`: its items sit
// closer together than a window's. The lines of text in it are left in
// `unread`, when given, for reading afterwards.
QList<QRect> seen(const QImage &shot, const QRect &origin, const QRect &area, bool dense,
                  DesktopScanner::Unread *unread = nullptr) {
    if (shot.isNull() || origin.isEmpty())
        return {};
    // A scaled monitor's picture has more pixels than the layout has units.
    const double scale = double(shot.width()) / origin.width();
    const QRect local = area.intersected(origin).translated(-origin.topLeft());
    const QRect pixels(qRound(local.x() * scale), qRound(local.y() * scale), qRound(local.width() * scale),
                       qRound(local.height() * scale));
    const QImage part = shot.copy(pixels);
    QList<QRect> sentences;
    QList<QRect> targets;
    QList<QRect> pieces;
    for (const QRect &rect : detectTargets(part, dense, scale, unread ? &sentences : nullptr, unread ? &pieces : nullptr)) {
        targets << QRect(qRound(rect.x() / scale) + area.x(), qRound(rect.y() / scale) + area.y(),
                         qRound(rect.width() / scale), qRound(rect.height() / scale));
    }
    if (unread) {
        *unread = {part, sentences, {}, {}, scale, area.topLeft()};
        for (const QRect &rect : std::as_const(pieces))
            unread->pieces << QRect(qRound(rect.x() / scale) + area.x(), qRound(rect.y() / scale) + area.y(),
                                    qRound(rect.width() / scale), qRound(rect.height() / scale));
    }
    return targets;
}

} // namespace

QList<QRect> DesktopScanner::read(const Unread &unread, const QList<QRect> &known) {
    QList<QRect> links;
    for (const QRect &rect : writtenLinks(unread.picture, unread.sentences)) {
        const QRect link(qRound(rect.x() / unread.scale) + unread.origin.x(), qRound(rect.y() / unread.scale) + unread.origin.y(),
                         qRound(rect.width() / unread.scale), qRound(rect.height() / unread.scale));
        // A link the window named, or one seen by its colour, is not new.
        if (std::none_of(known.cbegin(), known.cend(), [&](const QRect &k) { return k.intersects(link); })
            && std::none_of(unread.plain.cbegin(), unread.plain.cend(), [&](const QRect &p) { return p.contains(link.center()); }))
            links << link;
    }
    return tidyTargets(links).mid(0, kMostRead);
}

ScanResult DesktopScanner::scan(bool wantTargets, const QString &windowAddress, Unread *unread) {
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
    Unread text;
    for (const QRect &target : std::as_const(told.targets))
        targets << target.translated(window.geometry.topLeft());
    QList<QRect> plain;
    for (const QRect &rect : std::as_const(told.described))
        plain << rect.translated(window.geometry.topLeft());

    // The rest is found by looking. Bars never describe themselves, and
    // few windows describe all of themselves: a browser keeps its pages
    // back, a file manager its list, a terminal everything. So the window
    // is always looked at too, and what is seen is kept wherever the
    // window named nothing better.
    if (window.valid || !window.bars.isEmpty()) {
        // The window is pictured by itself where the compositor can do
        // that: nothing lying over it is then mistaken for part of it.
        // Otherwise, and for the bars, it is the screen that is pictured.
        const QImage own = window.valid && !window.handle.isEmpty() ? captureWindow(window.handle) : QImage();
        const QRect screen = !window.monitor.isEmpty() ? window.monitor : window.geometry;
        const QImage wide = own.isNull() || !window.bars.isEmpty() ? capture(screen) : QImage();
        const QImage &shot = own.isNull() ? wide : own;
        const QRect origin = own.isNull() ? screen : window.geometry;
        if (window.valid) {
            // What is seen counts only where the window said nothing: not
            // on a control it named, nor on what it called plain text or a
            // picture.
            const QList<QRect> looked = seen(shot, origin, window.geometry, false, &text);
            // A view the window doesn't place is placed by what is seen.
            QList<QRect> inWindow;
            for (const QRect &rect : std::as_const(text.pieces))
                inWindow << rect.translated(-window.geometry.topLeft());
            QPoint shift;
            if (!told.adriftTargets.isEmpty() && !shot.isNull()) {
                const double scale = double(shot.width()) / origin.width();
                const auto inLayout = [&](const QRect &r) {
                    return QRect(qRound(r.x() / scale), qRound(r.y() / scale), qRound(r.width() / scale), qRound(r.height() / scale));
                };
                QList<QRect> controls;
                for (const QRect &rect : std::as_const(told.adriftTargets))
                    controls << inLayout(rect);
                if (placeAdrift(controls, inWindow, window.geometry.size(), inLayout(QRect(QPoint(), told.adriftView)).size(), &shift)) {
                    shift += window.geometry.topLeft();
                    for (const QRect &rect : std::as_const(controls))
                        if (window.geometry.contains(rect.translated(shift)))
                            targets << rect.translated(shift);
                    for (const QRect &rect : std::as_const(told.adriftDescribed))
                        plain << inLayout(rect).translated(shift);
                }
            }
            const QList<QRect> known = targets;
            for (const QRect &found : looked) {
                const auto holds = [&](const QRect &p) { return p.contains(found.center()); };
                if (std::none_of(known.cbegin(), known.cend(), [&](const QRect &k) { return k.intersects(found); })
                    && std::none_of(plain.cbegin(), plain.cend(), holds))
                    targets << found;
            }
            text.plain = plain;
        }
        for (const QRect &bar : window.bars)
            targets += seen(wide, screen, bar, true);
    }

    // A link written like the words around it takes reading to find,
    // which is slow: the caller's to do later, or done here and now.
    const bool readable = !text.sentences.isEmpty() && !QStandardPaths::findExecutable("tesseract").isEmpty();
    if (readable && unread) {
        *unread = text;
        result.toCome = kMostRead;
    } else if (readable) {
        targets += read(text, targets);
    }
    result.targets = tidyTargets(targets);
    if (!window.valid && result.targets.isEmpty())
        result.problem = ScanResult::NoWindow;
    return result;
}

void DesktopScanner::start(bool wantTargets) {
    QThread *thread = QThread::create([this, wantTargets, window = m_window] {
        Unread unread;
        const ScanResult result = scan(wantTargets, window, &unread);
        QMetaObject::invokeMethod(this, [this, result] { emit finished(result); }, Qt::QueuedConnection);
        if (result.toCome) {
            const QList<QRect> links = read(unread, result.targets);
            QMetaObject::invokeMethod(this, [this, links] { emit later(links); }, Qt::QueuedConnection);
        }
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}
