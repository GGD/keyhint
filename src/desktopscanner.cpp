#include "desktopscanner.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusReply>
#include <QDBusVariant>
#include <QHash>
#include <QImage>
#include <QLocalSocket>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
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

// What one of the window's descriptions comes to once it is known where it
// lies: its controls and its plain text, relative to the window.
struct Told {
    QList<QRect> targets, plain;
    double agreed = 0;
};

// Of the descriptions the bus gave for a window, those to go by: for each
// of the process's applications, the one that agrees best with the picture,
// by the share of its controls that have something seen in them. An
// application with one window is taken at its word; with several, the
// winner has to be mostly right, or none of them is this window. A view
// that doesn't say where it is has to be placed by the picture first.
QList<Told> believed(const QList<AccessibleScan> &scans, const QList<QRect> &pieces, const QSize &window, double scale,
                     const QString &kind) {
    const auto inLayout = [scale](const QRect &r) {
        return QRect(qRound(r.x() / scale), qRound(r.y() / scale), qRound(r.width() / scale), qRound(r.height() / scale));
    };
    QHash<int, Told> best;
    QHash<int, int> rivals;
    for (const AccessibleScan &scan : scans)
        ++rivals[scan.source];
    for (const AccessibleScan &scan : scans) {
        Told told;
        if (!scan.adriftTargets.isEmpty()) {
            QList<QRect> controls;
            for (const QRect &rect : scan.adriftTargets)
                controls << inLayout(rect);
            // Its text is laid on the picture along with its controls:
            // a page may have few controls, but hardly ever no words.
            QList<QRect> marks = controls;
            for (const QRect &rect : scan.adriftDescribed)
                marks << inLayout(rect);
            // Where an application puts its view is a matter of its
            // layout, the same for every page shown in it. So a place the
            // picture has once made plain is remembered, for the pages
            // (a game, a video, a blank one) that give it nothing to go on.
            const QSize view = inLayout(QRect(QPoint(), scan.adriftView)).size();
            const QString layout = QString("%1/%2x%3/%4x%5").arg(kind).arg(window.width()).arg(window.height())
                                       .arg(view.width()).arg(view.height());
            QSettings remembered(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/keyhint/views.ini",
                                 QSettings::IniFormat);
            QPoint shift;
            if (placeAdrift(marks, pieces, window, view, &shift)) {
                if (!kind.isEmpty() && remembered.value(layout).toPoint() != shift)
                    remembered.setValue(layout, shift);
            } else if (!kind.isEmpty() && !view.isEmpty() && remembered.contains(layout)) {
                shift = remembered.value(layout).toPoint();
            } else {
                continue;
            }
            for (const QRect &rect : std::as_const(controls))
                told.targets << rect.translated(shift);
            for (const QRect &rect : scan.adriftDescribed)
                told.plain << inLayout(rect).translated(shift);
        } else {
            // A control nothing is seen of is under something else (a link
            // scrolled beneath a bar that stays put is still "showing"), and
            // a click there would land on what covers it. What is seen in
            // two controls that cross, neither inside the other, is the ink
            // of the one it sits nearer the middle of. A field is the
            // exception: an empty one may show as nothing at all.
            for (const QRect &control : scan.targets) {
                QList<QRect> crossing;
                for (const QRect &other : scan.targets)
                    if (other != control && other.intersects(control) && !other.contains(control) && !control.contains(other))
                        crossing << other;
                const auto own = [&](const QRect &p) {
                    if (!control.contains(p.center()))
                        return false;
                    const int near = (p.center() - control.center()).manhattanLength();
                    return std::none_of(crossing.cbegin(), crossing.cend(), [&](const QRect &other) {
                        return other.contains(p.center()) && (p.center() - other.center()).manhattanLength() < near;
                    });
                };
                if (pieces.isEmpty() || scan.fields.contains(control) || std::any_of(pieces.cbegin(), pieces.cend(), own))
                    told.targets << control;
            }
            told.plain = scan.described;
        }
        int holding = 0;
        for (const QRect &control : std::as_const(told.targets))
            holding += std::any_of(pieces.cbegin(), pieces.cend(), [&](const QRect &p) { return control.contains(p.center()); });
        told.agreed = told.targets.isEmpty() ? 0 : double(holding) / told.targets.size();
        const bool alone = rivals.value(scan.source) == 1;
        if (!alone && told.agreed < 0.6)
            continue;
        // A name like the title breaks a near tie.
        if (scan.titled)
            told.agreed += 0.05;
        if (!best.contains(scan.source) || told.agreed > best[scan.source].agreed)
            best[scan.source] = told;
    }
    return best.values();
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
    QList<QRect> pieces, joined;
    for (const QRect &rect : detectTargets(part, dense, scale, unread ? &sentences : nullptr, unread ? &pieces : nullptr,
                                           unread ? &joined : nullptr)) {
        targets << QRect(qRound(rect.x() / scale) + area.x(), qRound(rect.y() / scale) + area.y(),
                         qRound(rect.width() / scale), qRound(rect.height() / scale));
    }
    if (unread) {
        *unread = {part, sentences, {}, {}, {}, scale, area.topLeft()};
        for (const QRect &rect : std::as_const(joined))
            unread->joined << QRect(qRound(rect.x() / scale) + area.x(), qRound(rect.y() / scale) + area.y(),
                                    qRound(rect.width() / scale), qRound(rect.height() / scale));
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

QStringList DesktopScanner::check(const QString &windowAddress) {
    QStringList lines;
    const auto has = [](const char *tool) { return !QStandardPaths::findExecutable(tool).isEmpty(); };
    lines << QString("compositor: %1").arg(qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE") ? "Hyprland"
                                           : qEnvironmentVariableIsSet("SWAYSOCK") ? "sway" : "not one keyhint knows");
    lines << QString("grim, for pictures of the screen: %1").arg(has("grim") ? "found" : "MISSING");
    lines << QString("tesseract, for reading written links: %1").arg(has("tesseract") ? "found" : "not installed (optional)");
    const bool bus = accessibilityBusAnswers();
    lines << QString("accessibility bus: %1").arg(bus ? "answers" : "DOES NOT ANSWER");
    if (bus) {
        QDBusMessage get = QDBusMessage::createMethodCall("org.a11y.Bus", "/org/a11y/bus", "org.freedesktop.DBus.Properties", "Get");
        get << "org.a11y.Status" << "IsEnabled";
        const QDBusReply<QDBusVariant> on = QDBusConnection::sessionBus().call(get, QDBus::Block, 300);
        lines << QString("accessibility switch: %1").arg(on.isValid() && on.value().variant().toBool()
                                                              ? "on" : "off (keyhint turns it on when it runs)");
    }
    const FocusedWindow window = focusedWindow(windowAddress);
    if (!window.valid) {
        lines << "window: none has the keyboard";
        return lines;
    }
    lines << QString("window: %1 \"%2\"").arg(window.kind, window.title);
    lines << QString("pictured by itself: %1").arg(window.handle.isEmpty() ? "no, as part of the screen" : "yes");
    if (bus) {
        int controls = 0, adrift = 0;
        const QList<AccessibleScan> told = describeWindow(window.pid, window.title, window.geometry.size());
        for (const AccessibleScan &scan : told) {
            controls += int(scan.targets.size());
            adrift += int(scan.adriftTargets.size());
        }
        if (told.isEmpty())
            lines << "describes itself: no. It is seen and read instead. A Chromium or Electron application joins the "
                     "accessibility bus only if the switch was on when it started: restart it once.";
        else
            lines << QString("describes itself: yes, %1 controls%2").arg(controls + adrift)
                         .arg(adrift ? QString(", %1 of them in a view it doesn't place (placed by the picture)").arg(adrift) : QString());
    }
    return lines;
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

    QList<QRect> targets, plain;
    Unread text;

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
            // What the window says is laid against what is seen of it.
            QList<QRect> pieces;
            // Both the smallest things and what they join up into: a
            // button is laid on its icon, a line of text on its words.
            for (const QRect &rect : text.pieces + text.joined)
                pieces << rect.translated(-window.geometry.topLeft());
            const double scale = shot.isNull() ? 1 : double(shot.width()) / origin.width();
            // What the window says about itself is exact, and comes
            // before anything seen. A description that plainly is this
            // window's ends the search among its application's others.
            QList<AccessibleScan> told;
            if (accessibilityBusAnswers()) {
                // Qt only describes itself once something says it is
                // listening, and Chromium only if that was so when it
                // started. It is the switch a screen reader flips.
                QDBusMessage enable = QDBusMessage::createMethodCall("org.a11y.Bus", "/org/a11y/bus",
                                                                     "org.freedesktop.DBus.Properties", "Set");
                enable << "org.a11y.Status" << "IsEnabled" << QVariant::fromValue(QDBusVariant(true));
                QDBusConnection::sessionBus().call(enable, QDBus::Block, 300);
                told = describeWindow(window.pid, window.title, window.geometry.size(), [&](const AccessibleScan &scan) {
                    const QList<Told> sure = believed({scan}, pieces, window.geometry.size(), scale, window.kind);
                    return !sure.isEmpty() && sure.first().agreed >= 0.85;
                });
            }
            const QList<Told> said = believed(told, pieces, window.geometry.size(), scale, window.kind);
            for (const Told &one : said) {
                for (QRect rect : one.targets) {
                    if (!QRect(QPoint(), window.geometry.size()).intersects(rect))
                        continue;
                    // A control is shown where it can be seen: a link may
                    // own a whole column and show as one small icon in it.
                    QRect ink;
                    for (const QRect &piece : std::as_const(pieces))
                        if (rect.contains(piece))
                            ink |= piece;
                    if (!ink.isEmpty())
                        rect = ink;
                    targets << rect.translated(window.geometry.topLeft());
                }
                for (const QRect &rect : one.plain)
                    plain << rect.translated(window.geometry.topLeft());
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
