#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QRect>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include "pointer.h"
#include "scanner.h"

// One run of keyhint: scan the focused window, show hints or the scroll
// frame, turn keys into a click or wheel turns, and finish. Grid mode labels
// cells instead of controls, for windows that don't say what is in them.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString mode READ mode CONSTANT)
    Q_PROPERTY(QVariantList hints READ hints NOTIFY changed)
    Q_PROPERTY(QRect window READ window NOTIFY changed)
    Q_PROPERTY(QString typed READ typed NOTIFY typedChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    Q_PROPERTY(bool grid READ grid NOTIFY changed)

public:
    enum Mode { Hint, Grid, Scroll };

    Backend(Mode mode, Scanner *scanner, Pointer *pointer, QObject *parent = nullptr);

    void start();
    // The screen the overlay covers, so positions can be told to it in its
    // own coordinates.
    void setScreen(const QRect &geometry);

    QString mode() const { return m_mode == Scroll ? QStringLiteral("scroll") : QStringLiteral("hint"); }
    // True while the hints are grid cells rather than the window's controls.
    bool grid() const { return m_gridStage != NoGrid; }
    // Each hint is its label, the rectangle it points at, and where its
    // tag goes (tagX, tagY, tagWidth, tagHeight) so no two tags overlap.
    QVariantList hints() const { return m_hints; }
    QRect window() const { return m_result.window.translated(-m_screen.topLeft()); }
    QString typed() const { return m_typed; }
    // Empty, or why there is nothing to do: "no-window", "no-targets", or
    // "no-pointer".
    // The window words it, so it follows the language.
    QString problem() const { return m_problem; }

    Q_INVOKABLE void key(int key, const QString &text, int modifiers);

signals:
    void changed();
    void typedChanged();
    // The scan is in: show the overlay on the screen holding this rectangle.
    void ready(const QRect &area);
    // The overlay has to be gone before the click, or it would take it.
    void dismiss();
    void finished();

private:
    void scanned(const ScanResult &result);
    void found(const QList<QRect> &targets);
    void fail(const QString &problem);
    void hintKey(int key, int modifiers);
    void scrollKey(int key, int modifiers);
    void showGrid();
    void refine(const QRect &cell);
    void click(const QPoint &position, int modifiers);
    void layOut();

    Mode m_mode;
    Scanner *m_scanner;
    Pointer *m_pointer;
    ScanResult m_result;
    // What the labels point at: the scan's targets, or the grid's cells.
    QList<QRect> m_targets;
    QStringList m_labels;
    // Labels kept back for targets that are found after the hints are up.
    QStringList m_spare;
    bool m_waiting = false;
    QVariantList m_hints;
    enum GridStage { NoGrid, Cells, Spots };
    GridStage m_gridStage = NoGrid;
    QRect m_cell;
    QRect m_screen;
    QString m_typed;
    QString m_problem;
    QTimer m_giveUp;
    bool m_done = false;
    // A scroll key held down picks up speed.
    int m_heldKey = 0, m_heldFor = 0;
    QElapsedTimer m_sinceScroll;
};
