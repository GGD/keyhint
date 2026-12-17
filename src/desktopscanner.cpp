#include "desktopscanner.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusReply>
#include <QDBusVariant>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QThread>

#include "accessible.h"
#include "compositor.h"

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

} // namespace

ScanResult DesktopScanner::scan(bool wantTargets, const QString &windowAddress) {
    ScanResult result;
    const FocusedWindow window = focusedWindow(windowAddress);
    if (!window.valid) {
        result.problem = ScanResult::NoWindow;
        return result;
    }
    result.window = window.geometry;
    result.cursorKnown = window.cursorKnown;
    result.cursor = window.cursor;
    if (!wantTargets)
        return result;

    // Qt and Chromium only describe themselves once something says it is
    // listening, and they follow the switch live. It is the one a screen
    // reader flips; applications started later see it from the start.
    QDBusMessage enable = QDBusMessage::createMethodCall("org.a11y.Bus", "/org/a11y/bus",
                                                         "org.freedesktop.DBus.Properties", "Set");
    enable << "org.a11y.Status" << "IsEnabled" << QVariant::fromValue(QDBusVariant(true));
    QDBusConnection::sessionBus().call(enable, QDBus::Block, 300);

    if (!accessibilityBusAnswers()) {
        result.problem = ScanResult::NoAccessibility;
        return result;
    }
    const AccessibleScan found = scanAccessibleWindow(window.pid, window.title, window.geometry.size());
    if (!found.reachable) {
        result.problem = ScanResult::NoAccessibility;
        return result;
    }
    for (const QRect &target : found.targets)
        result.targets << target.translated(window.geometry.topLeft());
    return result;
}

void DesktopScanner::start(bool wantTargets) {
    QThread *thread = QThread::create([this, wantTargets] {
        const ScanResult result = scan(wantTargets);
        QMetaObject::invokeMethod(this, [this, result] { emit finished(result); }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}
