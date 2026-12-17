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
// A straight edge longer than this is a border or a divider, not a glyph.
constexpr int kLongestStroke = 48;
// Detection goes in two steps. First the smallest things: a word, an
// icon, a picture, each the ink that is this close together.
constexpr int kGlueAcross = 3, kGlueDown = 3;
// Then those are put together as a reader would: things on one line, this
// near each other, and of a size (a word and the next word, an icon and its
// label). A picture beside a name is not of a size with it and stays
// apart; so do two lines, which are not on one line.
constexpr int kJoinAcross = 14, kJoinAcrossDense = 7;
// Anything up to this tall is of a size with a line of text.
constexpr int kLineHeight = 24;
// Two lines set so tightly that their letters touch show as one thing
// taller than this with an empty band through its middle.
constexpr int kTallerThanALine = 26;
// What is left of an outline once its long straight parts are gone: rounded
// corners no bigger than this, short sides no thicker than half of it.
constexpr int kCornerSide = 14;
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

QList<QRect> detectTargets(const QImage &source, bool dense, double scale, QList<QRect> *sentences,
                           QList<QRect> *pieces, QList<QRect> *wholes) {
    const auto scaled = [scale](int units) { return qMax(1, qRound(units * scale)); };
    const int joinAcross = scaled(dense ? kJoinAcrossDense : kJoinAcross);
    const int glueAcross = scaled(kGlueAcross), glueDown = scaled(kGlueDown);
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

    std::vector<uchar> strokeEnd(size_t(width) * height, 0);
    // Long straight strokes go: the outlines of panels, fields, and
    // buttons, which would otherwise tie everything inside them together.
    for (int y = 0; y < height; ++y) {
        uchar *row = &edge[size_t(y) * width];
        for (int x = 0; x < width;) {
            int end = x;
            while (end < width && row[end])
                ++end;
            if (end - x > longestStroke) {
                std::fill(row + x, row + end, 0);
                strokeEnd[size_t(y) * width + x] = strokeEnd[size_t(y) * width + end - 1] = 1;
            }
            x = end + 1;
        }
    }
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height;) {
            int end = y;
            while (end < height && edge[size_t(end) * width + x])
                ++end;
            if (end - y > longestStroke) {
                for (int i = y; i < end; ++i)
                    edge[size_t(i) * width + x] = 0;
                strokeEnd[size_t(y) * width + x] = strokeEnd[size_t(end - 1) * width + x] = 1;
            }
            y = end + 1;
        }
    }

    // The smallest things: close the gaps inside a word or an icon.
    for (int y = 0; y < height; ++y) {
        uchar *row = &edge[size_t(y) * width];
        int last = -1;
        for (int x = 0; x < width; ++x) {
            if (!row[x])
                continue;
            if (last >= 0 && x - last > 1 && x - last <= glueAcross)
                std::fill(row + last + 1, row + x, uchar(Filled));
            last = x;
        }
    }
    for (int x = 0; x < width; ++x) {
        int last = -1;
        for (int y = 0; y < height; ++y) {
            if (!edge[size_t(y) * width + x])
                continue;
            if (last >= 0 && y - last > 1 && y - last <= glueDown)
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
        QRect rect() const { return QRect(QPoint(left, top), QPoint(right, bottom)); }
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

    QList<QRect> pictures;
    std::vector<Box> things;
    for (size_t id = 0; id < boxes.size(); ++id) {
        const Box &box = boxes[id];
        if (box.right < 0)
            continue;
        const QRect rect = box.rect();
        if (rect.width() > pictureSide && rect.height() > pictureSide) {
            if (box.clear >= 3)
                pictures << rect;
            continue;
        }
        // What is left of an outline whose long straight parts went above:
        // its corners, and a side too short to have gone with them. They
        // are small or thin, and they touch where a stroke ended.
        if ((rect.width() <= scaled(kCornerSide) && rect.height() <= scaled(kCornerSide))
            || qMin(rect.width(), rect.height()) <= scaled(kCornerSide) / 2) {
            const QRect around = rect.adjusted(-2, -2, 2, 2).intersected(QRect(0, 0, width, height));
            bool corner = false;
            for (int y = around.top(); y <= around.bottom() && !corner; ++y)
                for (int x = around.left(); x <= around.right() && !corner; ++x)
                    corner = strokeEnd[size_t(y) * width + x];
            if (corner)
                continue;
        }
        // Two tightly set lines whose letters touch: apart again at the
        // emptiest row between them, if it is all but empty.
        if (rect.height() > scaled(kTallerThanALine) && !dense) {
            std::vector<int> inked(size_t(rect.height()), 0), sharp(size_t(rect.height()), 0);
            for (int y = rect.top(); y <= rect.bottom(); ++y) {
                for (int x = rect.left(); x <= rect.right(); ++x) {
                    const size_t at = size_t(y) * width + x;
                    if (label[at] < 0 || find(parent, label[at]) != int(id) || edge[at] == Filled)
                        continue;
                    ++inked[size_t(y - rect.top())];
                    sharp[size_t(y - rect.top())] += edge[at] == Clear;
                }
            }
            std::vector<int> sorted = inked;
            std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
            const int usual = sorted[sorted.size() / 2];
            const int from = rect.height() / 5, to = rect.height() - rect.height() / 5;
            const int emptiest = int(std::min_element(inked.begin() + from, inked.begin() + to) - inked.begin());
            if (inked[size_t(emptiest)] * 5 <= usual) {
                Box upper{box.left, box.top, box.right, box.top + emptiest - 1, 0, 0};
                Box lower{box.left, box.top + emptiest + 1, box.right, box.bottom, 0, 0};
                for (int i = 0; i < rect.height(); ++i) {
                    Box &half = i < emptiest ? upper : lower;
                    half.pixels += inked[size_t(i)];
                    half.clear += sharp[size_t(i)];
                }
                things.push_back(upper);
                things.push_back(lower);
                continue;
            }
        }
        things.push_back(box);
    }

    if (pieces)
        for (const Box &thing : things)
            if (thing.clear >= 3)
                *pieces << thing.rect();

    // Put together what belongs together on a line.
    std::sort(things.begin(), things.end(), [](const Box &a, const Box &b) { return a.left < b.left; });
    std::vector<int> group(things.size());
    std::iota(group.begin(), group.end(), 0);
    const int lineHeight = scaled(kLineHeight);
    const auto onOneLine = [lineHeight](const QRect &a, const QRect &b) {
        const int shared = qMin(a.bottom(), b.bottom()) - qMax(a.top(), b.top()) + 1;
        const int small = qMin(a.height(), b.height()), big = qMax(a.height(), b.height());
        return shared * 2 >= small && (big <= small * 2 || big <= lineHeight);
    };
    for (size_t i = 0; i < things.size(); ++i) {
        const QRect a = things[i].rect();
        for (size_t j = i + 1; j < things.size() && things[j].left <= a.right() + joinAcross; ++j) {
            const QRect b = things[j].rect();
            // What lies inside a thing is part of it: the face in a
            // picture, the strokes of an icon. Not so for something too
            // big to be a target itself, which is a frame around others.
            const auto holds = [&](const QRect &outer, const QRect &inner) {
                return outer.width() <= maxWidth && outer.height() <= maxHeight && outer.contains(inner);
            };
            if (onOneLine(a, b) || holds(a, b) || holds(b, a)) {
                const int x = find(group, int(i)), y = find(group, int(j));
                group[size_t(qMax(x, y))] = qMin(x, y);
            }
        }
    }
    std::vector<Box> joined(things.size());
    for (size_t i = 0; i < things.size(); ++i) {
        Box &whole = joined[size_t(find(group, int(i)))];
        whole.left = qMin(whole.left, things[i].left);
        whole.top = qMin(whole.top, things[i].top);
        whole.right = qMax(whole.right, things[i].right);
        whole.bottom = qMax(whole.bottom, things[i].bottom);
        whole.pixels += things[i].pixels;
        whole.clear += things[i].clear;
    }

    QList<QRect> shapes;
    for (const Box &box : joined) {
        // Faint all through: grain, a gradient, a shadow.
        if (box.right < 0 || box.clear < 3)
            continue;
        const QRect rect = box.rect();
        if (rect.width() < minSide || rect.height() < minSide || rect.height() > maxHeight)
            continue;
        // A shape that barely fills its box is a stray corner or a thin arc.
        if (box.pixels * 6 < rect.width() * rect.height() && box.pixels < 40 * scale * scale)
            continue;
        shapes << rect;
    }
    std::sort(shapes.begin(), shapes.end(), [](const QRect &a, const QRect &b) {
        return a.y() != b.y() ? a.y() < b.y() : a.x() < b.x();
    });
    shapes.removeIf([&](const QRect &shape) {
        return std::any_of(pictures.cbegin(), pictures.cend(),
                           [&](const QRect &picture) { return picture.contains(shape.center()); });
    });

    if (wholes)
        *wholes = shapes;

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
                // The next piece of a sentence is on the line of the piece
                // before it and of a size with it, as words are. A picture
                // beside the text is neither, and starts no sentence.
                const QRect &shape = shapes[next], &before = shapes[line.last()];
                if (shape.x() - reach.right() <= sameSentence && onOneLine(before, shape)) {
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
