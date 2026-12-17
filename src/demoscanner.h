#pragma once

#include <QTimer>

#include "scanner.h"

// A canned scan, for looking at the overlay with no desktop behind it:
// `omarchy agent look app` and the README's screenshot.
class DemoScanner : public Scanner {
    Q_OBJECT

public:
    using Scanner::Scanner;

    void start(bool wantTargets) override {
        ScanResult result;
        result.window = QRect(40, 40, 880, 600);
        if (wantTargets) {
            for (int i = 0; i < 5; ++i)
                result.targets << QRect(64 + i * 96, 60, 80, 32);
            for (int i = 0; i < 6; ++i)
                result.targets << QRect(64, 140 + i * 44, 200, 32);
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 3; ++column)
                    result.targets << QRect(320 + column * 190, 140 + row * 150, 170, 130);
            result.targets << QRect(700, 590, 90, 36) << QRect(806, 590, 90, 36);
            // A row of small icons close together, as a toolbar has.
            for (int i = 0; i < 10; ++i)
                result.targets << QRect(600 + i * 30, 64, 24, 24);
        }
        QTimer::singleShot(0, this, [this, result] { emit finished(result); });
    }
};

class DemoPointer : public Pointer {
public:
    bool available() override { return true; }
    void moveTo(const QPoint &) override {}
    void click(const QPoint &, Button, int) override {}
    void scroll(int, int) override {}
};
