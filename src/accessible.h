#pragma once

#include <QList>
#include <QRect>
#include <QSize>
#include <QString>

// What the accessibility bus says can be clicked in one window. Rectangles
// are relative to the window's top left corner.
struct AccessibleScan {
    // False when the accessibility bus itself can't be reached.
    bool reachable = false;
    // False when no application on the bus owns the window.
    bool windowFound = false;
    QList<QRect> targets;
    // What the window says is there but not for clicking: plain text and
    // pictures. Nothing seen on top of these is a target.
    QList<QRect> described;
    // The same two for a view set somewhere inside the window by a host
    // that doesn't say where (a browser built around an embedded engine):
    // relative to the view's own corner, wherever that is.
    QList<QRect> adriftTargets, adriftDescribed;
    // How big that view is, which bounds where in the window it can be.
    QSize adriftView;
};

// Finds where such a view sits: the one shift that lays its controls onto
// things of their size that can be seen in the window. False when no shift
// stands out, and the view stays unplaced. `seen` is relative to the window.
// `view` is the view's own size: it lies wholly inside the window, which
// often leaves it very little room to be anywhere else.
bool placeAdrift(const QList<QRect> &controls, const QList<QRect> &seen, const QSize &window, const QSize &view,
                 QPoint *shift);

// Walks the AT-SPI tree of the window process `pid` shows as `title`.
// Blocks, bounded by a deadline, so it is called off the GUI thread; all of
// libatspi stays on the calling thread.
AccessibleScan scanAccessibleWindow(qint64 pid, const QString &title, const QSize &size);

// Drops rectangles that land on the same spot as an earlier one, as a link
// and the text inside it do, and sorts the rest in reading order.
QList<QRect> tidyTargets(const QList<QRect> &targets);
