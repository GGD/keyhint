#pragma once

#include <QList>

#include <functional>
#include <QRect>
#include <QSize>
#include <QString>

// What the accessibility bus says can be clicked in one window. Rectangles
// are relative to the window's top left corner.
struct AccessibleScan {
    // Which of the process's applications on the bus this is from, and
    // whether its name is like the window's title. An application with
    // several windows gives one of these for each; which is this window's
    // is settled by the picture of the window, the name only a hint.
    int source = 0;
    bool titled = false;
    QList<QRect> targets;
    // What the window says is there but not for clicking: plain text and
    // pictures. Nothing seen on top of these is a target.
    QList<QRect> described;
    // The targets that are for typing in, which may well show as nothing.
    QList<QRect> fields;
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

// Walks the AT-SPI trees that may be the window process `pid` shows as
// `title`: one for each application the process is on the bus, or a few
// where it can't be told which. Blocks, bounded by a deadline, so it is
// called off the GUI thread; all of libatspi stays on the calling thread.
// `settles` is asked about each as it is found; true ends the search among
// the rest of that application's windows.
QList<AccessibleScan> describeWindow(qint64 pid, const QString &title, const QSize &size,
                                     const std::function<bool(const AccessibleScan &)> &settles = {});

// Drops rectangles that land on the same spot as an earlier one, as a link
// and the text inside it do, and sorts the rest in reading order.
QList<QRect> tidyTargets(const QList<QRect> &targets);
