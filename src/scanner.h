#pragma once

#include <QList>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QString>

// What a scan of the desktop found. Rectangles are in the compositor's
// layout coordinates, the same space monitors are placed in.
struct ScanResult {
    enum Problem { None, NoWindow };

    Problem problem = None;
    // Empty when no window has the keyboard, which still leaves the bar.
    QRect window;
    // The monitor all of it is on, when the compositor says.
    QRect monitor;
    QList<QRect> targets;
    // Where the pointer is, when the compositor can say.
    bool cursorKnown = false;
    QPoint cursor;
};
Q_DECLARE_METATYPE(ScanResult)

// Finds the focused window and, when asked, what can be clicked in it.
// Tests and the offscreen look use a fake.
class Scanner : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // Answers once with finished(), from the GUI thread.
    virtual void start(bool wantTargets) = 0;

signals:
    void finished(const ScanResult &result);
};
