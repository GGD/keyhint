#include "visual.h"

#include <QVarLengthArray>

#include <cstdlib>
#include <numeric>
#include <vector>

namespace {

// How far two neighbouring pixels must differ to count as an edge.
constexpr int kContrast = 28;
// A straight edge longer than this is a border or a divider, not a glyph.
constexpr int kLongestStroke = 48;
// Gaps this small are closed, so the letters of a label become one shape
// while two buttons side by side stay two.
constexpr int kJoinAcross = 14, kJoinAcrossDense = 7, kJoinDown = 3;
// What is kept: bigger than a speck, smaller than a picture or a paragraph.
constexpr int kMinSide = 7, kMaxWidth = 420, kMaxHeight = 150;
constexpr int kMostTargets = 600;

int find(std::vector<int> &parent, int i) {
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

} // namespace

QList<QRect> detectTargets(const QImage &source, bool dense) {
    const int joinAcross = dense ? kJoinAcrossDense : kJoinAcross;
    const QImage image = source.convertToFormat(QImage::Format_Grayscale8);
    const int width = image.width(), height = image.height();
    if (width < 3 || height < 3)
        return {};

    // Edges: where brightness changes sharply to the right or below.
    std::vector<uchar> edge(size_t(width) * height, 0);
    for (int y = 0; y < height - 1; ++y) {
        const uchar *row = image.constScanLine(y), *below = image.constScanLine(y + 1);
        uchar *out = &edge[size_t(y) * width];
        for (int x = 0; x < width - 1; ++x)
            out[x] = std::abs(row[x] - row[x + 1]) > kContrast || std::abs(row[x] - below[x]) > kContrast;
    }

    // Long straight strokes go: the outlines of panels, fields, and
    // buttons, which would otherwise tie everything inside them together.
    for (int y = 0; y < height; ++y) {
        uchar *row = &edge[size_t(y) * width];
        for (int x = 0; x < width;) {
            int end = x;
            while (end < width && row[end])
                ++end;
            if (end - x > kLongestStroke)
                std::fill(row + x, row + end, 0);
            x = end + 1;
        }
    }
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height;) {
            int end = y;
            while (end < height && edge[size_t(end) * width + x])
                ++end;
            if (end - y > kLongestStroke)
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
                std::fill(row + last + 1, row + x, 2);
            last = x;
        }
    }
    for (int x = 0; x < width; ++x) {
        int last = -1;
        for (int y = 0; y < height; ++y) {
            if (!edge[size_t(y) * width + x])
                continue;
            if (last >= 0 && y - last > 1 && y - last <= kJoinDown)
                for (int i = last + 1; i < y; ++i)
                    edge[size_t(i) * width + x] = 2;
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
        int left = INT_MAX, top = INT_MAX, right = -1, bottom = -1, pixels = 0;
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
        }
    }

    QList<QRect> targets;
    for (const Box &box : boxes) {
        if (box.right < 0)
            continue;
        const QRect rect(QPoint(box.left, box.top), QPoint(box.right, box.bottom));
        if (rect.width() < kMinSide || rect.height() < kMinSide || rect.width() > kMaxWidth
            || rect.height() > kMaxHeight)
            continue;
        // A shape that barely fills its box is a stray corner or a thin arc.
        if (box.pixels * 6 < rect.width() * rect.height() && box.pixels < 40)
            continue;
        targets << rect;
        if (targets.size() >= kMostTargets)
            break;
    }
    return targets;
}
