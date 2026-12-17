// GLib's headers use `signals` as a member name, which Qt defines as a
// macro, so they come before anything from Qt.
#include <atspi/atspi.h>

#include "accessible.h"

#include <QElapsedTimer>
#include <QHash>
#include <QThread>

#include <algorithm>

namespace {

struct Walk {
    QList<QRect> targets, described, fields;
    // The page, when there is one: its rectangle is the view it is in.
    QRect page;
    QRect bounds;
    // The rectangle, in the application's own coordinates, that the
    // compositor's window covers, and how many pixels one of its units is.
    QRectF content;
    double scale = 1;
    QElapsedTimer clock;
    int visited = 0;
};

// A stuck application must not hold the hints back for long.
constexpr int kDeadlineMs = 1200;
// How long a window that has just been woken gets to describe itself.
constexpr int kWakeMs = 150;
// How many windows of one application are tried when none is named.
constexpr int kMostCandidates = 5;
constexpr int kMaxNodes = 8000;
constexpr int kMaxChildren = 600;
constexpr int kMaxDepth = 80;

bool clickableRole(AtspiRole role) {
    switch (role) {
    case ATSPI_ROLE_BUTTON:
    case ATSPI_ROLE_PUSH_BUTTON_MENU:
    case ATSPI_ROLE_TOGGLE_BUTTON:
    case ATSPI_ROLE_SWITCH:
    case ATSPI_ROLE_CHECK_BOX:
    case ATSPI_ROLE_RADIO_BUTTON:
    case ATSPI_ROLE_LINK:
    case ATSPI_ROLE_MENU:
    case ATSPI_ROLE_MENU_ITEM:
    case ATSPI_ROLE_CHECK_MENU_ITEM:
    case ATSPI_ROLE_RADIO_MENU_ITEM:
    case ATSPI_ROLE_TEAROFF_MENU_ITEM:
    case ATSPI_ROLE_PAGE_TAB:
    case ATSPI_ROLE_COMBO_BOX:
    case ATSPI_ROLE_ENTRY:
    case ATSPI_ROLE_PASSWORD_TEXT:
    case ATSPI_ROLE_SPIN_BUTTON:
    case ATSPI_ROLE_SLIDER:
    case ATSPI_ROLE_LIST_ITEM:
    case ATSPI_ROLE_TREE_ITEM:
    case ATSPI_ROLE_COLUMN_HEADER:
    case ATSPI_ROLE_TABLE_COLUMN_HEADER:
        return true;
    default:
        return false;
    }
}

// Roles that hold other things: focusable, but clicking their middle means
// nothing, and their children get hints of their own.
bool containerRole(AtspiRole role) {
    switch (role) {
    case ATSPI_ROLE_APPLICATION:
    case ATSPI_ROLE_FRAME:
    case ATSPI_ROLE_WINDOW:
    case ATSPI_ROLE_DIALOG:
    case ATSPI_ROLE_ALERT:
    case ATSPI_ROLE_FILLER:
    case ATSPI_ROLE_PANEL:
    case ATSPI_ROLE_ROOT_PANE:
    case ATSPI_ROLE_LAYERED_PANE:
    case ATSPI_ROLE_GLASS_PANE:
    case ATSPI_ROLE_OPTION_PANE:
    case ATSPI_ROLE_SCROLL_PANE:
    case ATSPI_ROLE_SPLIT_PANE:
    case ATSPI_ROLE_VIEWPORT:
    case ATSPI_ROLE_INTERNAL_FRAME:
    case ATSPI_ROLE_DOCUMENT_FRAME:
    case ATSPI_ROLE_DOCUMENT_WEB:
    case ATSPI_ROLE_DOCUMENT_TEXT:
    case ATSPI_ROLE_DOCUMENT_EMAIL:
    case ATSPI_ROLE_DOCUMENT_SPREADSHEET:
    case ATSPI_ROLE_DOCUMENT_PRESENTATION:
    case ATSPI_ROLE_LIST:
    case ATSPI_ROLE_LIST_BOX:
    case ATSPI_ROLE_TREE:
    case ATSPI_ROLE_TREE_TABLE:
    case ATSPI_ROLE_TABLE:
    case ATSPI_ROLE_TABLE_ROW:
    case ATSPI_ROLE_TOOL_BAR:
    case ATSPI_ROLE_MENU_BAR:
    case ATSPI_ROLE_POPUP_MENU:
    case ATSPI_ROLE_PAGE_TAB_LIST:
    case ATSPI_ROLE_GROUPING:
    case ATSPI_ROLE_SECTION:
    case ATSPI_ROLE_FORM:
    case ATSPI_ROLE_LANDMARK:
    case ATSPI_ROLE_SCROLL_BAR:
    case ATSPI_ROLE_SEPARATOR:
    case ATSPI_ROLE_TITLE_BAR:
    case ATSPI_ROLE_STATUS_BAR:
        return true;
    default:
        return false;
    }
}

bool windowExtents(AtspiAccessible *node, QRect *rect) {
    AtspiComponent *component = atspi_accessible_get_component_iface(node);
    if (!component)
        return false;
    AtspiRect *extents = atspi_component_get_extents(component, ATSPI_COORD_TYPE_WINDOW, nullptr);
    g_object_unref(component);
    if (!extents)
        return false;
    *rect = QRect(extents->x, extents->y, extents->width, extents->height);
    g_free(extents);
    return true;
}

// Where the window's content really is. A toolkit's idea of its window can
// be larger than what the compositor shows (Chromium counts the shadow it
// would draw, even when it draws none) and in other units (Chromium again,
// scaled by the desktop's text size). The first thing inside the frame that
// sits at an even margin from all four sides is the content.
QRectF contentRect(AtspiAccessible *frame, const QRect &frameRect) {
    QList<AtspiAccessible *> queue{static_cast<AtspiAccessible *>(g_object_ref(frame))};
    QRectF content = frameRect;
    bool found = false;
    for (int looked = 0; !queue.isEmpty() && looked < 40; ++looked) {
        AtspiAccessible *node = queue.takeFirst();
        QRect rect;
        if (!found && node != frame && windowExtents(node, &rect)) {
            const int margin = rect.x() - frameRect.x();
            if (margin > 0 && margin <= 64 && rect.y() - frameRect.y() == margin
                && frameRect.right() - rect.right() == margin && frameRect.bottom() - rect.bottom() == margin) {
                content = rect;
                found = true;
            }
        }
        if (!found && (node == frame || rect == frameRect)) {
            const int children = qMin(atspi_accessible_get_child_count(node, nullptr), 12);
            for (int i = 0; i < children; ++i)
                if (AtspiAccessible *child = atspi_accessible_get_child_at_index(node, i, nullptr))
                    queue << child;
        }
        g_object_unref(node);
    }
    return content;
}

// Text and pictures that are only that.
bool plainRole(AtspiRole role) {
    switch (role) {
    case ATSPI_ROLE_STATIC:
    case ATSPI_ROLE_LABEL:
    case ATSPI_ROLE_PARAGRAPH:
    case ATSPI_ROLE_HEADING:
    case ATSPI_ROLE_IMAGE:
    case ATSPI_ROLE_ICON:
        return true;
    default:
        return false;
    }
}

void walk(AtspiAccessible *node, Walk &state, int depth, bool inWeb = false) {
    if (depth > kMaxDepth || ++state.visited > kMaxNodes || state.clock.elapsed() > kDeadlineMs)
        return;

    AtspiStateSet *states = atspi_accessible_get_state_set(node);
    const bool showing = atspi_state_set_contains(states, ATSPI_STATE_SHOWING)
                         && atspi_state_set_contains(states, ATSPI_STATE_VISIBLE);
    const bool focusable = atspi_state_set_contains(states, ATSPI_STATE_FOCUSABLE);
    const bool editable = atspi_state_set_contains(states, ATSPI_STATE_EDITABLE);
    const bool enabled = atspi_state_set_contains(states, ATSPI_STATE_ENABLED)
                         || atspi_state_set_contains(states, ATSPI_STATE_SENSITIVE);
    const bool ownsChildren = atspi_state_set_contains(states, ATSPI_STATE_MANAGES_DESCENDANTS);
    g_object_unref(states);

    // What is hidden hides everything in it; the window itself is taken as
    // shown, since the compositor says it has the keyboard. Not so in a
    // page: a bar that stays put while its page scrolls is still showing
    // when the part of the page it belongs to has long gone off the top.
    if (depth > 0 && !showing && !inWeb)
        return;

    const AtspiRole role = atspi_accessible_get_role(node, nullptr);
    if (role == ATSPI_ROLE_DOCUMENT_WEB && state.page.isEmpty() && windowExtents(node, &state.page)) {
        // A page that describes itself is described all over: what it
        // names no control is not one, whatever it looks like.
        state.described << QRectF(state.page).translated(-state.content.topLeft() * state.scale).toRect();
    }
    const bool wanted = depth > 0 && enabled && showing
                        && (clickableRole(role) || ((focusable || editable) && !containerRole(role)));
    if (wanted || (depth > 0 && showing && plainRole(role))) {
        QRect rect;
        if (windowExtents(node, &rect)) {
            // A web page is already in pixels, and only shifted by where
            // the content starts; everything else is in the toolkit's units.
            const QPointF origin = state.content.topLeft();
            const QRectF placed = inWeb ? QRectF(rect).translated(-origin * state.scale)
                                        : QRectF((rect.x() - origin.x()) * state.scale,
                                                 (rect.y() - origin.y()) * state.scale,
                                                 rect.width() * state.scale, rect.height() * state.scale);
            rect = placed.toRect().intersected(state.bounds);
            if (rect.width() >= 4 && rect.height() >= 4)
                (wanted ? state.targets : state.described) << rect;
            if (wanted && editable && rect.width() >= 4 && rect.height() >= 4)
                state.fields << rect;
        }
    }

    if (ownsChildren)
        return;
    const int children = qMin(atspi_accessible_get_child_count(node, nullptr), kMaxChildren);
    for (int i = 0; i < children; ++i) {
        if (AtspiAccessible *child = atspi_accessible_get_child_at_index(node, i, nullptr)) {
            walk(child, state, depth + 1, inWeb || role == ATSPI_ROLE_DOCUMENT_WEB);
            g_object_unref(child);
        }
    }
}

QString nameOf(AtspiAccessible *node) {
    gchar *name = atspi_accessible_get_name(node, nullptr);
    const QString text = QString::fromUtf8(name);
    g_free(name);
    return text;
}

// The application's window on the bus that is the one the compositor
// focused: the active one, else the one with its title, else the only one.
// The windows of `application` that may be the one titled `title`: every
// one that is showing, those named like it first, since a name is a hint
// and no more (two windows can share one, and a browser names a window
// after a page it no longer shows). The caller owns them; `named` says how
// many of the first are the named ones.
QList<AtspiAccessible *> findWindows(AtspiAccessible *application, const QString &title, int *named) {
    QList<AtspiAccessible *> like, others;
    const int count = atspi_accessible_get_child_count(application, nullptr);
    for (int i = 0; i < count; ++i) {
        AtspiAccessible *window = atspi_accessible_get_child_at_index(application, i, nullptr);
        if (!window)
            continue;
        AtspiStateSet *states = atspi_accessible_get_state_set(window);
        const bool isShown = atspi_state_set_contains(states, ATSPI_STATE_SHOWING);
        g_object_unref(states);
        // The compositor's title and the name on the bus are the same
        // text or one a cut of the other: a browser's page has its title
        // with the browser's own name after it.
        const QString name = nameOf(window);
        if (!title.isEmpty() && !name.isEmpty() && (name.startsWith(title) || title.startsWith(name)))
            like << window;
        else if (isShown)
            others << window;
        else
            g_object_unref(window);
    }
    *named = int(qMin(like.size(), qsizetype(kMostCandidates)));
    const QList<AtspiAccessible *> all = like + others;
    for (AtspiAccessible *window : all.mid(kMostCandidates))
        g_object_unref(window);
    return all.mid(0, kMostCandidates);
}

} // namespace

// Chromium, and so every Electron application, keeps its windows and
// pages undescribed until something asks for a window's attributes; then
// the whole of it is there within a few hundredths of a second. Asking
// costs nothing anywhere else.
void wake(AtspiAccessible *window) {
    if (GHashTable *attributes = atspi_accessible_get_attributes(window, nullptr))
        g_hash_table_unref(attributes);
    if (atspi_accessible_get_child_count(window, nullptr) > 0)
        return;
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < kWakeMs) {
        QThread::msleep(10);
        atspi_accessible_clear_cache(window);
        if (atspi_accessible_get_child_count(window, nullptr) > 0) {
            // The page follows the window's own controls by a moment.
            QThread::msleep(40);
            atspi_accessible_clear_cache(window);
            return;
        }
    }
}

QList<AccessibleScan> describeWindow(qint64 pid, const QString &title, const QSize &size,
                                     const std::function<bool(const AccessibleScan &)> &settles) {
    QList<AccessibleScan> scans;

    // libatspi dispatches on a GLib main context; one of its own keeps it
    // off the GUI thread's, where Qt runs GLib's default context.
    static GMainContext *context = g_main_context_new();
    atspi_set_main_context(context);
    // The caller has checked that the bus answers; without one, libatspi aborts.
    if (!atspi_get_a11y_bus())
        return scans;
    atspi_init();
    atspi_set_timeout(400, 1500);

    QElapsedTimer clock;
    clock.start();
    AtspiAccessible *desktop = atspi_get_desktop(0);
    if (!desktop)
        return scans;
    const int applications = atspi_accessible_get_child_count(desktop, nullptr);
    for (int i = 0; i < applications; ++i) {
        AtspiAccessible *application = atspi_accessible_get_child_at_index(desktop, i, nullptr);
        if (!application)
            continue;
        // One process can be several applications on the bus: a browser
        // whose own controls and whose pages come from different toolkits
        // registers once for each. Every one of them is walked.
        if (atspi_accessible_get_process_id(application, nullptr) == pid) {
            int named = 0;
            const QList<AtspiAccessible *> windows = findWindows(application, title, &named);
            bool settled = false;
            for (qsizetype at = 0; at < windows.size(); ++at) {
                AtspiAccessible *window = windows[at];
                if (settled) {
                    g_object_unref(window);
                    continue;
                }
                wake(window);
                AccessibleScan scan;
                scan.source = i;
                scan.titled = at < named;
                Walk state;
                state.bounds = QRect(QPoint(0, 0), size);
                state.clock = clock;
                bool placed = true;
                QRect frame;
                if (windowExtents(window, &frame) && !frame.isEmpty()) {
                    state.content = frame.size() == size ? QRectF(frame) : contentRect(window, frame);
                    // Both axes have to agree, or the difference isn't a scale.
                    const double across = size.width() / state.content.width();
                    const double down = size.height() / state.content.height();
                    if (qAbs(across - down) < 0.02 && across > 0.4 && across < 4)
                        state.scale = across;
                    else if (frame.width() < size.width() && frame.height() < size.height())
                        // A view set somewhere inside the window, which
                        // doesn't say where.
                        placed = false;
                }
                if (!placed) {
                    // Its page is in pixels from the view's corner on.
                    state.content = QRectF(frame.topLeft(), QSizeF(1, 1));
                    state.scale = 1;
                }
                walk(window, state, 0);
                (placed ? scan.targets : scan.adriftTargets) = tidyTargets(state.targets);
                (placed ? scan.described : scan.adriftDescribed) = state.described;
                if (placed)
                    scan.fields = state.fields;
                scan.adriftView = placed ? QSize() : state.page.size();
                if (!state.targets.isEmpty()) {
                    scans << scan;
                    settled = settles && settles(scan);
                }
                g_object_unref(window);
            }
        }
        g_object_unref(application);
    }
    g_object_unref(desktop);
    return scans;
}

bool placeAdrift(const QList<QRect> &controls, const QList<QRect> &seen, const QSize &window, const QSize &view,
                 QPoint *shift) {
    // The room the view has in the window. Without its size, anywhere.
    const int roomAcross = view.isEmpty() ? window.width() : qMax(0, window.width() - view.width()) + 2;
    const int roomDown = view.isEmpty() ? window.height() : qMax(0, window.height() - view.height()) + 2;
    // What is seen of a control is its ink: it fits in the box the control
    // gives for itself, fills a fair part of it, and sits in its middle.
    const auto inkOf = [](const QRect &control, const QRect &thing) {
        return thing.width() <= control.width() + 2 && thing.height() <= control.height() + 2
               && thing.width() * thing.height() * 4 >= control.width() * control.height();
    };
    const QList<QRect> some = controls.mid(0, 400);

    // Any true place puts some control's middle on its ink's middle, so
    // those are the places worth trying, the most proposed first.
    QHash<QPair<int, int>, int> proposed;
    for (const QRect &control : some) {
        for (const QRect &thing : seen) {
            if (!inkOf(control, thing))
                continue;
            const QPoint by = thing.center() - control.center();
            if (by.x() >= 0 && by.y() >= 0 && by.x() <= roomAcross && by.y() <= roomDown)
                ++proposed[qMakePair(by.x() / 2, by.y() / 2)];
        }
    }
    QList<QPair<int, QPoint>> tries;
    for (auto it = proposed.cbegin(); it != proposed.cend(); ++it)
        if (it.value() >= 3)
            tries << qMakePair(it.value(), QPoint(it.key().first * 2, it.key().second * 2));
    std::sort(tries.begin(), tries.end(), [](const auto &a, const auto &b) { return a.first > b.first; });

    // A place is as good as the number of controls it puts on ink of
    // their own: each control counts once, however much lies near it. In
    // a list every row looks like the next, and a place one row off fits
    // nearly as many; what it misses is the ends of the list and whatever
    // stands alone, and that is what tells the two apart.
    // Places a few pixels apart are one place, found twice.
    const auto elsewhere = [](const QPoint &a, const QPoint &b) {
        return qAbs(a.x() - b.x()) > 8 || qAbs(a.y() - b.y()) > 8;
    };
    int most = 0, next = 0, inside = 0;
    QPoint best;
    for (const auto &attempt : tries.mid(0, 40)) {
        const QPoint by = attempt.second;
        int fitted = 0, within = 0;
        for (const QRect &control : some) {
            const QRect placed = control.translated(by);
            if (!QRect(QPoint(0, 0), window).contains(placed))
                continue;
            ++within;
            fitted += std::any_of(seen.cbegin(), seen.cend(), [&](const QRect &thing) {
                const QPoint off = thing.center() - placed.center();
                return qAbs(off.x()) <= 3 && qAbs(off.y()) <= 3 && inkOf(control, thing);
            });
        }
        if (fitted > most) {
            // The runner-up is the best of the places that are elsewhere.
            if (elsewhere(by, best))
                next = most;
            most = fitted;
            best = by;
            inside = within;
        } else if (elsewhere(by, best)) {
            next = qMax(next, fitted);
        }
    }
    if (most < 4 || most * 6 < inside || most < next + qMax(3, most / 10))
        return false;
    *shift = best;
    return true;
}

QList<QRect> tidyTargets(const QList<QRect> &targets) {
    QList<QRect> kept;
    for (const QRect &rect : targets) {
        const QPoint center = rect.center();
        const bool duplicate = std::any_of(kept.cbegin(), kept.cend(), [&](const QRect &other) {
            return (other.center() - center).manhattanLength() <= 8;
        });
        if (!duplicate)
            kept << rect;
    }
    // Rows first, then left to right, with a little slack so things on one
    // line that differ by a pixel or two stay in order.
    std::stable_sort(kept.begin(), kept.end(), [](const QRect &a, const QRect &b) {
        const int rowA = a.center().y() / 12, rowB = b.center().y() / 12;
        return rowA != rowB ? rowA < rowB : a.x() < b.x();
    });
    return kept;
}
