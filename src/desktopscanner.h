#pragma once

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
    static ScanResult scan(bool wantTargets, const QString &windowAddress = {});

private:
    QString m_window;
};
