#pragma once

#include <QImage>
#include <QList>
#include <QRect>

// Finds what looks like something to click in a picture of a window: runs of
// text and icons, each as one rectangle in the image's pixels. It is how a
// window that tells the accessibility bus nothing still gets hints.
// `dense` is for bars, where separate items sit as close as the words of a
// label do elsewhere.
QList<QRect> detectTargets(const QImage &image, bool dense = false);
