#pragma once

#include <QByteArray>
#include <QPoint>
#include <QRect>
#include <QString>

// The window that has the keyboard, as the compositor places it.
struct FocusedWindow {
    bool valid = false;
    qint64 pid = 0;
    QString title;
    QRect geometry;
    bool cursorKnown = false;
    QPoint cursor;
};

// Asks Hyprland, or sway when that is what is running. Blocks for the few
// milliseconds the answer takes, so it is called off the GUI thread.
// `address` names another Hyprland window instead (as `hyprctl clients`
// gives it), for looking at a window without focusing it.
FocusedWindow focusedWindow(const QString &address = {});

// The parsers behind it, apart so tests can feed them canned answers.
FocusedWindow parseHyprlandWindow(const QByteArray &activeWindowJson, const QByteArray &cursorJson = {});
FocusedWindow parseSwayTree(const QByteArray &treeJson);
