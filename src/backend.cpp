#include "backend.h"

#include <QVariantMap>

#include "labels.h"

namespace {
// Roughly what one wheel notch scrolls, to turn half a window into notches.
constexpr int kNotchPixels = 100;
// Browsers cap one wheel event at about a screenful, so the ends of a page
// are reached by many of them.
constexpr int kTurnsToTheEnd = 150;
// A grid cell is about this big, and a window has at most this many each
// way, so two keys name any cell.
constexpr int kCellWidth = 150, kCellHeight = 100, kMaxCells = 14;
// A cell divides into this many spots, one key each.
constexpr int kSpotColumns = 4, kSpotRows = 3;

// `area` cut into columns by rows, row by row, with no pixel left over.
QList<QRect> divide(const QRect &area, int columns, int rows) {
    QList<QRect> cells;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const int left = area.x() + area.width() * column / columns;
            const int top = area.y() + area.height() * row / rows;
            const int right = area.x() + area.width() * (column + 1) / columns;
            const int bottom = area.y() + area.height() * (row + 1) / rows;
            cells << QRect(left, top, right - left, bottom - top);
        }
    }
    return cells;
}
} // namespace

Backend::Backend(Mode mode, Scanner *scanner, Pointer *pointer, QObject *parent)
    : QObject(parent), m_mode(mode), m_scanner(scanner), m_pointer(pointer) {
    connect(m_scanner, &Scanner::finished, this, &Backend::scanned);
    // A problem is shown briefly; nobody should have to dismiss it.
    m_giveUp.setSingleShot(true);
    m_giveUp.setInterval(1600);
    connect(&m_giveUp, &QTimer::timeout, this, &Backend::finished);
}

void Backend::start() {
    m_scanner->start(m_mode == Hint);
}

void Backend::setScreen(const QRect &geometry) {
    m_screen = geometry;
    emit changed();
}

QVariantList Backend::hints() const {
    QVariantList hints;
    for (int i = 0; i < m_labels.size(); ++i) {
        const QRect rect = m_targets.at(i).translated(-m_screen.topLeft());
        hints << QVariantMap{{"label", m_labels.at(i)},
                             {"x", rect.x()},
                             {"y", rect.y()},
                             {"width", rect.width()},
                             {"height", rect.height()}};
    }
    return hints;
}

void Backend::fail(const QString &problem) {
    m_problem = problem;
    m_giveUp.start();
    emit changed();
    emit ready(m_result.window);
}

void Backend::scanned(const ScanResult &result) {
    m_result = result;
    if (result.problem == ScanResult::NoWindow)
        return fail("no-window");
    if (!m_pointer->available())
        return fail("no-pointer");

    if (m_mode == Scroll) {
        // The wheel turns whatever is under the pointer, so bring it to the
        // focused window unless it is there already.
        if (!result.cursorKnown || !result.window.contains(result.cursor))
            m_pointer->moveTo(result.window.center());
    } else if (m_mode == Grid) {
        showGrid();
    } else if (result.targets.isEmpty()) {
        // Terminals, canvases, and applications with accessibility off say
        // nothing about what is in them. Hints are only ever put on real
        // controls; the grid, on its own key, reaches everything else.
        return fail("no-targets");
    } else {
        m_targets = result.targets;
        m_labels = hintLabels(m_targets.size());
    }
    emit changed();
    emit ready(result.window);
}

void Backend::showGrid() {
    const QRect window = m_result.window;
    const int columns = qBound(1, qRound(double(window.width()) / kCellWidth), kMaxCells);
    const int rows = qBound(1, qRound(double(window.height()) / kCellHeight), kMaxCells);
    m_gridStage = Cells;
    m_targets = divide(window, columns, rows);
    if (m_targets.size() <= kHintAlphabet.size()) {
        // A handful of cells needs only one key each.
        m_labels = hintLabels(m_targets.size());
    } else {
        // Row, then column, so a row shares its first key.
        m_labels.clear();
        for (int row = 0; row < rows; ++row)
            for (int column = 0; column < columns; ++column)
                m_labels << QString(kHintAlphabet.at(row)) + kHintAlphabet.at(column);
    }
    if (!m_typed.isEmpty()) {
        m_typed.clear();
        emit typedChanged();
    }
}

void Backend::refine(const QRect &cell) {
    m_gridStage = Spots;
    m_cell = cell;
    m_targets = divide(cell, kSpotColumns, kSpotRows);
    m_labels = hintLabels(m_targets.size());
    m_typed.clear();
    emit typedChanged();
    emit changed();
}

void Backend::click(const QPoint &position, int modifiers) {
    m_done = true;
    emit dismiss();
    Pointer::Button button = Pointer::Left;
    int times = 1;
    if (modifiers & Qt::ShiftModifier)
        button = Pointer::Right;
    else if (modifiers & Qt::ControlModifier)
        button = Pointer::Middle;
    else if (modifiers & Qt::AltModifier)
        times = 2;
    m_pointer->click(position, button, times);
    emit finished();
}

void Backend::key(int key, const QString &, int modifiers) {
    if (m_done)
        return;
    // A bare modifier is the start of a chord, not an answer.
    if (key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Meta)
        return;
    if (key == Qt::Key_Escape || !m_problem.isEmpty()) {
        m_done = true;
        emit finished();
        return;
    }
    if (m_mode == Scroll)
        scrollKey(key, modifiers);
    else
        hintKey(key, modifiers);
}

void Backend::hintKey(int key, int modifiers) {
    if (key == Qt::Key_Backspace) {
        if (!m_typed.isEmpty()) {
            m_typed.chop(1);
            emit typedChanged();
        } else if (m_gridStage == Spots) {
            // Back out of the cell to pick another.
            showGrid();
            emit changed();
        }
        return;
    }
    // The middle of the cell is right there, without another key to find.
    if (m_gridStage == Spots && (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter))
        return click(m_cell.center(), modifiers);

    // The key, not its text: held modifiers change the text, and the
    // modifier is how the kind of click is chosen.
    if (key < Qt::Key_A || key > Qt::Key_Z)
        return;
    const QString next = m_typed + QChar('a' + (key - Qt::Key_A));

    const int exact = m_labels.indexOf(next);
    if (exact < 0) {
        // A key that leads to no hint is ignored rather than ending the run.
        for (const QString &label : std::as_const(m_labels)) {
            if (label.startsWith(next)) {
                m_typed = next;
                emit typedChanged();
                break;
            }
        }
        return;
    }

    // A cell too small to be worth dividing is clicked as it is.
    const QRect target = m_targets.at(exact);
    if (m_gridStage == Cells && target.width() >= 60 && target.height() >= 45)
        return refine(target);
    click(target.center(), modifiers);
}

void Backend::scrollKey(int key, int modifiers) {
    const int page = qMax(1, m_result.window.height() / 2 / kNotchPixels);
    const auto toTheEnd = [&](int direction) {
        for (int i = 0; i < kTurnsToTheEnd; ++i)
            m_pointer->scroll(0, direction * page * 2);
    };
    switch (key) {
    case Qt::Key_J: case Qt::Key_Down: m_pointer->scroll(0, 1); break;
    case Qt::Key_K: case Qt::Key_Up: m_pointer->scroll(0, -1); break;
    case Qt::Key_H: case Qt::Key_Left: m_pointer->scroll(-1, 0); break;
    case Qt::Key_L: case Qt::Key_Right: m_pointer->scroll(1, 0); break;
    case Qt::Key_D: case Qt::Key_PageDown: m_pointer->scroll(0, page); break;
    case Qt::Key_U: case Qt::Key_PageUp: m_pointer->scroll(0, -page); break;
    case Qt::Key_G: toTheEnd(modifiers & Qt::ShiftModifier ? 1 : -1); break;
    case Qt::Key_Home: toTheEnd(-1); break;
    case Qt::Key_End: toTheEnd(1); break;
    case Qt::Key_Q:
        m_done = true;
        emit finished();
        break;
    default: break;
    }
}
