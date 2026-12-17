#pragma once

#include <QPoint>

// The pointer keyhint drives. Positions are in layout coordinates. Tests use
// a fake that records what it was asked.
class Pointer {
public:
    enum Button { Left, Right, Middle };

    virtual ~Pointer() = default;

    // False when the compositor offers no way to drive the pointer.
    virtual bool available() = 0;
    virtual void moveTo(const QPoint &position) = 0;
    virtual void click(const QPoint &position, Button button, int times) = 0;
    // Wheel notches; positive is down and right.
    virtual void scroll(int horizontal, int vertical) = 0;
};
