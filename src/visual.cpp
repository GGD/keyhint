#include "visual.h"

#include <QVarLengthArray>

#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <vector>

namespace {

// How far two neighbouring pixels must differ to count as an edge. A faint
// difference counts only as part of a shape that has a clear one somewhere:
// the dim strokes of an icon, but not the grain of a flat background.
constexpr int kContrast = 28, kFaintContrast = 13;
enum : uchar { Faint = 1, Clear = 2, Filled = 4 };
// Anything this big both ways is a picture, and what is found inside one is
// its content, not a control.
constexpr int kPictureSide = 150;
// A straight edge longer than this is a border or a divider, not a glyph.
constexpr int kLongestStroke = 48;
// Gaps this small are closed, so the letters of a label become one shape
// while two buttons side by side stay two.
constexpr int kJoinAcross = 14, kJoinAcrossDense = 7, kJoinDown = 3;
// What is kept: bigger than a speck, smaller than a picture or a paragraph.
constexpr int kMinSide = 7, kMaxWidth = 420, kMaxHeight = 150;
constexpr int kMostTargets = 600;
// Pieces of one line of running text sit this close; separate controls on a
// row (tabs, toolbar buttons) sit further apart.
constexpr int kSameSentence = 22;

int find(std::vector<int> &parent, int i) {
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

} // namespace

QList<QRect> detectTargets(const QImage &source, bool dense, double scale) {
    const auto scaled = [scale](int units) { return qMax(1, qRound(units * scale)); };
    const int joinAcross = scaled(dense ? kJoinAcrossDense : kJoinAcross), joinDown = scaled(kJoinDown);
    const int longestStroke = scaled(kLongestStroke), minSide = scaled(kMinSide);
    const int maxWidth = scaled(kMaxWidth), maxHeight = scaled(kMaxHeight);
    const int sameSentence = scaled(kSameSentence), pictureSide = scaled(kPictureSide);
    const QImage image = source.convertToFormat(QImage::Format_Grayscale8);
    const int width = image.width(), height = image.height();
    if (width < 3 || height < 3)
        return {};

    // Edges: where brightness changes sharply to the right or below.
    std::vector<uchar> edge(size_t(width) * height, 0);
    for (int y = 0; y < height - 1; ++y) {
        const uchar *row = image.constScanLine(y), *below = image.constScanLine(y + 1);
        uchar *out = &edge[size_t(y) * width];
        for (int x = 0; x < width - 1; ++x) {
            const int change = qMax(std::abs(row[x] - row[x + 1]), std::abs(row[x] - below[x]));
            out[x] = change > kContrast ? Clear : change > kFaintContrast ? Faint : 0;
        }
    }

    // Long straight strokes go: the outlines of panels, fields, and
    // buttons, which would otherwise tie everything inside them together.
    for (int y = 0; y < height; ++y) {
        uchar *row = &edge[size_t(y) * width];
        for (int x = 0; x < width;) {
            int end = x;
            while (end < width && row[end])
                ++end;
            if (end - x > longestStroke)
                std::fill(row + x, row + end, 0);
            x = end + 1;
        }
    }
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height;) {
            int end = y;
            while (end < height && edge[size_t(end) * width + x])
                ++end;
            if (end - y > longestStroke)
                for (int i = y; i < end; ++i)
                    edge[size_t(i) * width + x] = 0;
            y = end + 1;
        }
    }

    // Close small gaps, across and then down.
    for (int y = 0; y < height; ++y) {
        uchar *row = &edge[size_t(y) * width];
        int last = -1;
        for (int x = 0; x < width; ++x) {
            if (!row[x])
                continue;
            if (last >= 0 && x - last > 1 && x - last <= joinAcross)
                std::fill(row + last + 1, row + x, uchar(Filled));
            last = x;
        }
    }
    for (int x = 0; x < width; ++x) {
        int last = -1;
        for (int y = 0; y < height; ++y) {
            if (!edge[size_t(y) * width + x])
                continue;
            if (last >= 0 && y - last > 1 && y - last <= joinDown)
                for (int i = last + 1; i < y; ++i)
                    edge[size_t(i) * width + x] = Filled;
            last = y;
        }
    }

    // Label connected shapes, joining labels that meet.
    std::vector<int> label(size_t(width) * height, -1);
    std::vector<int> parent;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t at = size_t(y) * width + x;
            if (!edge[at])
                continue;
            const int left = x > 0 ? label[at - 1] : -1;
            const int up = y > 0 ? label[at - width] : -1;
            if (left < 0 && up < 0) {
                label[at] = int(parent.size());
                parent.push_back(int(parent.size()));
            } else if (left >= 0 && up >= 0) {
                const int a = find(parent, left), b = find(parent, up);
                label[at] = qMin(a, b);
                parent[qMax(a, b)] = qMin(a, b);
            } else {
                label[at] = left >= 0 ? left : up;
            }
        }
    }

    struct Box {
        int left = INT_MAX, top = INT_MAX, right = -1, bottom = -1, pixels = 0, clear = 0;
    };
    std::vector<Box> boxes(parent.size());
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int id = label[size_t(y) * width + x];
            if (id < 0)
                continue;
            Box &box = boxes[find(parent, id)];
            box.left = qMin(box.left, x);
            box.top = qMin(box.top, y);
            box.right = qMax(box.right, x);
            box.bottom = qMax(box.bottom, y);
            ++box.pixels;
            box.clear += edge[size_t(y) * width + x] == Clear;
        }
    }

    QList<QRect> shapes, pictures;
    for (const Box &box : boxes) {
        // Faint all through: grain, a gradient, a shadow.
        if (box.right < 0 || box.clear < 3)
            continue;
        const QRect rect(QPoint(box.left, box.top), QPoint(box.right, box.bottom));
        if (rect.width() > pictureSide && rect.height() > pictureSide) {
            pictures << rect;
            continue;
        }
        if (rect.width() < minSide || rect.height() < minSide || rect.height() > maxHeight)
            continue;
        // A shape that barely fills its box is a stray corner or a thin arc.
        if (box.pixels * 6 < rect.width() * rect.height() && box.pixels < 40 * scale * scale)
            continue;
        shapes << rect;
    }
    shapes.removeIf([&](const QRect &shape) {
        return std::any_of(pictures.cbegin(), pictures.cend(),
                           [&](const QRect &picture) { return picture.contains(shape.center()); });
    });

    // Running text is not something to click: a sentence, a paragraph, a
    // terminal's output. It shows as shapes strung closely along one line
    // for longer than any control is wide, and the whole string goes.
    QList<bool> prose(shapes.size(), false);
    if (!dense) {
        QList<int> order(shapes.size());
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](int a, int b) { return shapes[a].x() < shapes[b].x(); });
        QList<bool> strung(shapes.size(), false);
        for (int start : std::as_const(order)) {
            if (strung[start])
                continue;
            QList<int> line{start};
            QRect reach = shapes[start];
            for (int next : std::as_const(order)) {
                if (strung[next] || next == start || shapes[next].x() < reach.x())
                    continue;
                const QRect &shape = shapes[next];
                const int shared = qMin(reach.bottom(), shape.bottom()) - qMax(reach.top(), shape.top());
                if (shape.x() - reach.right() <= sameSentence && shared * 2 > qMin(reach.height(), shape.height())) {
                    line << next;
                    reach = reach.united(shape);
                }
            }
            for (int member : std::as_const(line))
                strung[member] = true;
            if (reach.width() > maxWidth)
                for (int member : std::as_const(line))
                    prose[member] = true;
        }
    }

    QList<QRect> targets;
    for (int i = 0; i < shapes.size() && targets.size() < kMostTargets; ++i)
        if (!prose[i] && shapes[i].width() <= maxWidth)
            targets << shapes[i];
    return targets;
}
