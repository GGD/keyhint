#include "visual.h"

#include <QColor>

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
// A grown-together shape is at least this big, and comes apart at gaps
// at least this wide.
constexpr int kTallerThanALine = 30, kWiderThanAnIcon = 60, kColumnGap = 8, kRowGap = 2;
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
// A line at least this long may be a sentence with links in it; a link is
// at least this wide.
constexpr int kShortestSentence = 120, kNarrowestLink = 14;

// The links in a line of text: stretches written in a colour of their own
// while the words around them are plain. `line` is the box around the whole
// line, in the image's pixels. Nothing comes back for a line that is all
// one colour, or coloured all over (highlighted code), or whose coloured
// part is solid rather than lettering (an icon, a thumbnail).
QList<QRect> linksIn(const QImage &image, const QRect &line, int joinAcross, int narrowest) {
    constexpr int kClasses = 7; // plain, then six hues
    const int width = line.width(), height = line.height();

    // The background is the commonest colour, coarsely.
    std::vector<int> seen(4096, 0);
    for (int y = 0; y < height; ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(image.constScanLine(line.y() + y)) + line.x();
        for (int x = 0; x < width; ++x)
            ++seen[(qRed(row[x]) >> 4) << 8 | (qGreen(row[x]) >> 4) << 4 | qBlue(row[x]) >> 4];
    }
    const int commonest = int(std::max_element(seen.begin(), seen.end()) - seen.begin());
    const int backRed = (commonest >> 8) * 17, backGreen = (commonest >> 4 & 15) * 17, backBlue = (commonest & 15) * 17;

    // Sort the ink by colour, column by column. Only pixels well off the
    // background count, which leaves out the blended edges of letters.
    std::vector<uchar> kind(size_t(width) * height, 255);
    std::vector<int> columns(size_t(kClasses) * width, 0);
    int total[kClasses] = {};
    for (int y = 0; y < height; ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(image.constScanLine(line.y() + y)) + line.x();
        for (int x = 0; x < width; ++x) {
            const int red = qRed(row[x]), green = qGreen(row[x]), blue = qBlue(row[x]);
            if (std::abs(red - backRed) + std::abs(green - backGreen) + std::abs(blue - backBlue) < 150)
                continue;
            const int most = qMax(red, qMax(green, blue)), least = qMin(red, qMin(green, blue));
            const int which = most - least < 56 ? 0 : 1 + QColor(row[x]).hsvHue() / 60 % 6;
            kind[size_t(y) * width + x] = uchar(which);
            ++columns[size_t(which) * width + x];
            ++total[which];
        }
    }
    const int ink = std::accumulate(total, total + kClasses, 0);
    // Links stand out from plain words; with no plain words there is
    // nothing to stand out from.
    if (ink < 40 || total[0] * 12 < ink)
        return {};

    QList<QRect> links;
    for (int which = 1; which < kClasses; ++which) {
        if (total[which] < 20)
            continue;
        const int *column = &columns[size_t(which) * width];
        for (int x = 0; x < width;) {
            if (!column[x]) {
                ++x;
                continue;
            }
            int end = x, last = x;
            for (; end < width && end - last <= joinAcross; ++end)
                if (column[end])
                    last = end;
            const QRect run(x, 0, last - x + 1, height);
            x = last + 1;
            if (run.width() < narrowest)
                continue;
            int own = 0, other = 0, top = height, bottom = -1;
            for (int y = 0; y < height; ++y) {
                for (int i = run.left(); i <= run.right(); ++i) {
                    const uchar k = kind[size_t(y) * width + i];
                    if (k == which) {
                        ++own;
                        top = qMin(top, y);
                        bottom = qMax(bottom, y);
                    } else if (k != 255) {
                        ++other;
                    }
                }
            }
            // Mostly this colour, and lettering rather than a filled block.
            if (own * 10 < (own + other) * 7 || own * 2 > run.width() * (bottom - top + 1))
                continue;
            links << QRect(line.x() + run.x(), line.y() + top, run.width(), bottom - top + 1);
        }
    }
    // Colour all along the line is highlighting, not links.
    return links.size() <= 3 ? links : QList<QRect>();
}

int find(std::vector<int> &parent, int i) {
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

} // namespace

QList<QRect> detectTargets(const QImage &source, bool dense, double scale, QList<QRect> *sentences) {
    const auto scaled = [scale](int units) { return qMax(1, qRound(units * scale)); };
    const int joinAcross = scaled(dense ? kJoinAcrossDense : kJoinAcross), joinDown = scaled(kJoinDown);
    const int longestStroke = scaled(kLongestStroke), minSide = scaled(kMinSide);
    const int maxWidth = scaled(kMaxWidth), maxHeight = scaled(kMaxHeight);
    const int sameSentence = scaled(kSameSentence), pictureSide = scaled(kPictureSide);
    const QImage image = source.convertToFormat(QImage::Format_Grayscale8);
    const QImage colour = source.convertToFormat(QImage::Format_RGB32);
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
    // A shape taller than a line of text and wider than an icon may be
    // several things grown together: a picture beside a name with a link
    // under it. It comes apart where a clear gap runs through it, first
    // between columns, then between the rows of each.
    const auto inked = [&](const QRect &area, bool columns) {
        // Stretches of `area` with ink in them, along x or along y.
        QList<QPair<int, int>> runs;
        const int length = columns ? area.width() : area.height(), gap = scaled(columns ? kColumnGap : kRowGap);
        int start = -1, last = -1;
        for (int i = 0; i <= length; ++i) {
            bool ink = false;
            if (i < length) {
                const int span = columns ? area.height() : area.width();
                for (int j = 0; j < span && !ink; ++j) {
                    const int x = area.x() + (columns ? i : j), y = area.y() + (columns ? j : i);
                    const uchar value = edge[size_t(y) * width + x];
                    ink = value == Clear || value == Faint;
                }
            }
            if (ink) {
                if (start < 0)
                    start = i;
                last = i;
            }
            if (start >= 0 && (i == length || i - last >= gap)) {
                runs << qMakePair(start, last);
                start = -1;
            }
        }
        return runs;
    };
    for (qsizetype i = shapes.size() - 1; i >= 0; --i) {
        const QRect whole = shapes[i];
        if (dense || whole.height() <= scaled(kTallerThanALine) || whole.width() <= scaled(kWiderThanAnIcon))
            continue;
        QList<QRect> pieces;
        for (const auto &[left, right] : inked(whole, true)) {
            const QRect column(whole.x() + left, whole.y(), right - left + 1, whole.height());
            for (const auto &[top, bottom] : inked(column, false)) {
                const QRect piece(column.x(), column.y() + top, column.width(), bottom - top + 1);
                if (piece.width() >= minSide && piece.height() >= minSide)
                    pieces << piece;
            }
        }
        if (pieces.size() > 1) {
            shapes.removeAt(i);
            shapes += pieces;
        }
    }
    std::sort(shapes.begin(), shapes.end(), [](const QRect &a, const QRect &b) {
        return a.y() != b.y() ? a.y() < b.y() : a.x() < b.x();
    });
    shapes.removeIf([&](const QRect &shape) {
        return std::any_of(pictures.cbegin(), pictures.cend(),
                           [&](const QRect &picture) { return picture.contains(shape.center()); });
    });

    // Running text is not something to click: a sentence, a paragraph, a
    // terminal's output. It shows as shapes strung closely along one line
    // for longer than any control is wide, and the whole string goes.
    QList<bool> prose(shapes.size(), false);
    QList<QRect> links;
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
            // The links in a sentence are what there is to click in it, so
            // they stand in for the pieces of the sentence they are in.
            if (reach.width() >= scaled(kShortestSentence) && reach.height() <= maxHeight) {
                if (sentences)
                    *sentences << reach;
                const QList<QRect> found = linksIn(colour, reach, joinAcross, scaled(kNarrowestLink));
                for (const QRect &link : found)
                    for (int member : std::as_const(line))
                        if (shapes[member].intersects(link))
                            prose[member] = true;
                links += found;
            }
        }
    }

    QList<QRect> targets;
    for (int i = 0; i < shapes.size() && targets.size() < kMostTargets; ++i)
        if (!prose[i] && shapes[i].width() <= maxWidth)
            targets << shapes[i];
    targets += links;
    return targets;
}
