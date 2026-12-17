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
FocusedWindow focusedWindow();

// The parsers behind it, apart so tests can feed them canned answers.
FocusedWindow parseHyprlandWindow(const QByteArray &activeWindowJson, const QByteArray &cursorJson = {});
FocusedWindow parseSwayTree(const QByteArray &treeJson);
