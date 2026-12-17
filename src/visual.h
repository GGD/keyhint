#pragma once

#include <QImage>
#include <QList>
#include <QRect>

// Finds what looks like something to click in a picture of a window: runs of
// text and icons, each as one rectangle in the image's pixels. It is how a
// window that tells the accessibility bus nothing still gets hints.
// `dense` is for bars, where separate items sit as close as the words of a
// label do elsewhere. `scale` is how many of the image's pixels make one unit
// of the desktop's layout (2 on a monitor scaled to 200%), so sizes mean
// the same on every monitor. `sentences`, when asked for, takes the lines
// of running text, which are left out of what is returned.
// `pieces` takes every smallest thing found, kept as a target or not, and
// `joined` every shape they were put together into.
QList<QRect> detectTargets(const QImage &image, bool dense = false, double scale = 1,
                           QList<QRect> *sentences = nullptr, QList<QRect> *pieces = nullptr,
                           QList<QRect> *joined = nullptr);
