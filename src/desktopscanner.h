#pragma once

#include <QImage>

#include "scanner.h"

// The real scan: the compositor for the focused window, the accessibility
// bus for what is in it, both on a worker thread.
class DesktopScanner : public Scanner {
    Q_OBJECT

public:
    using Scanner::Scanner;

    void start(bool wantTargets) override;

    // Scan this Hyprland window rather than the focused one.
    void setWindow(const QString &address) { m_window = address; }

    // The same scan, blocking, for commands that have no window to keep alive.
    // The same scan, blocking, for commands that have no window to keep
    // alive. Given `unread`, it leaves the slow reading of written links
    // undone and says there what is left to read.
    struct Unread {
        QImage picture;
        QList<QRect> sentences;
        // Where the window says there is only plain text or a picture.
        QList<QRect> plain;
        // Every smallest thing seen, in layout coordinates.
        QList<QRect> pieces;
        // And everything they join up into, running text included.
        QList<QRect> joined;
        double scale = 1;
        QPoint origin;
    };
    static ScanResult scan(bool wantTargets, const QString &windowAddress = {}, Unread *unread = nullptr);
    // What the scan has to work with here, and what the focused window (or
    // the one given) offers it, a line each: for `keyhint check` and for
    // bug reports.
    static QStringList check(const QString &windowAddress = {});
    // What reading `unread` finds that is not among `known` already.
    static QList<QRect> read(const Unread &unread, const QList<QRect> &known);

private:
    QString m_window;
};
