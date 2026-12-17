#pragma once

#include <QByteArray>
#include <QList>
#include <QPoint>
#include <QRect>
#include <QString>

// The window that has the keyboard, as the compositor places it.
struct FocusedWindow {
    bool valid = false;
    // What the compositor's screenshot protocol knows the window by, when
    // it has such a name: the window can then be pictured by itself.
    QString handle;
    // The application's name for itself, the same for all its windows.
    QString kind;
    qint64 pid = 0;
    QString title;
    QRect geometry;
    bool cursorKnown = false;
    QPoint cursor;
    // The monitor the window is on (the focused one when there is no
    // window), and the bars and docks drawn on it above the windows.
    QRect monitor;
    QList<QRect> bars;
};

// Asks Hyprland, or sway when that is what is running. Blocks for the few
// milliseconds the answer takes, so it is called off the GUI thread.
// `address` names another Hyprland window instead (as `hyprctl clients`
// gives it), for looking at a window without focusing it.
FocusedWindow focusedWindow(const QString &address = {});

// The parsers behind it, apart so tests can feed them canned answers.
FocusedWindow parseHyprlandWindow(const QByteArray &activeWindowJson, const QByteArray &cursorJson = {});
FocusedWindow parseSwayTree(const QByteArray &treeJson);
// Fills in the monitor and its bars from `hyprctl monitors` and `layers`.
void parseHyprlandMonitors(FocusedWindow *window, const QByteArray &monitorsJson, const QByteArray &layersJson);
