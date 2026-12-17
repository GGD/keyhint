#include "waylandpointer.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QScreen>
#include <QThread>

#include <cstring>

#include <wayland-client.h>

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

namespace {

// Linux input event codes, as wl_pointer carries them.
constexpr quint32 kButtonLeft = 0x110, kButtonRight = 0x111, kButtonMiddle = 0x112;
// What one notch of a wheel reports on the axis.
constexpr int kNotchValue = 15;

quint32 now() {
    static QElapsedTimer clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return quint32(clock.elapsed());
}

void global(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    if (std::strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0)
        static_cast<WaylandPointer *>(data)->bind(registry, name, version);
}
void globalRemove(void *, wl_registry *, uint32_t) {}
const wl_registry_listener kRegistryListener = {global, globalRemove};

} // namespace

WaylandPointer::WaylandPointer() {
    auto *wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (!wayland)
        return;
    m_display = wayland->display();

    // A queue of its own, so waiting on the compositor here never runs
    // Qt's handlers from inside this one.
    m_queue = wl_display_create_queue(m_display);
    auto *wrapped = static_cast<wl_display *>(wl_proxy_create_wrapper(m_display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapped), m_queue);
    wl_registry *registry = wl_display_get_registry(wrapped);
    wl_proxy_wrapper_destroy(wrapped);
    wl_registry_add_listener(registry, &kRegistryListener, this);
    wl_display_roundtrip_queue(m_display, m_queue);
    wl_registry_destroy(registry);
}

WaylandPointer::~WaylandPointer() {
    if (m_device)
        zwlr_virtual_pointer_v1_destroy(m_device);
    if (m_manager)
        zwlr_virtual_pointer_manager_v1_destroy(m_manager);
    if (m_display)
        wl_display_flush(m_display);
    if (m_queue)
        wl_event_queue_destroy(m_queue);
}

void WaylandPointer::bind(wl_registry *registry, quint32 name, quint32 version) {
    m_manager = static_cast<zwlr_virtual_pointer_manager_v1 *>(
        wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, qMin(version, 2u)));
}

bool WaylandPointer::ensureDevice() {
    if (!m_manager)
        return false;
    if (!m_device)
        m_device = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(m_manager, nullptr);
    return m_device != nullptr;
}

// Waits until the compositor has handled everything sent so far.
void WaylandPointer::settle() {
    wl_display_roundtrip_queue(m_display, m_queue);
}

void WaylandPointer::moveTo(const QPoint &position) {
    if (!ensureDevice())
        return;
    // An absolute position is a fraction of the whole layout: the box
    // around every screen.
    QRect layout;
    const auto screens = QGuiApplication::screens();
    for (const QScreen *screen : screens)
        layout |= screen->geometry();
    if (layout.isEmpty())
        return;
    const QPoint local = position - layout.topLeft();
    zwlr_virtual_pointer_v1_motion_absolute(m_device, now(), quint32(qMax(0, local.x())),
                                            quint32(qMax(0, local.y())), quint32(layout.width()),
                                            quint32(layout.height()));
    zwlr_virtual_pointer_v1_frame(m_device);
    settle();
}

void WaylandPointer::click(const QPoint &position, Button button, int times) {
    if (!ensureDevice())
        return;
    moveTo(position);
    // The application learns the pointer arrived before it is pressed;
    // some only arm a widget once they have seen it hovered.
    QThread::msleep(30);
    const quint32 code = button == Right ? kButtonRight : button == Middle ? kButtonMiddle : kButtonLeft;
    for (int i = 0; i < times; ++i) {
        zwlr_virtual_pointer_v1_button(m_device, now(), code, WL_POINTER_BUTTON_STATE_PRESSED);
        zwlr_virtual_pointer_v1_frame(m_device);
        settle();
        QThread::msleep(15);
        zwlr_virtual_pointer_v1_button(m_device, now(), code, WL_POINTER_BUTTON_STATE_RELEASED);
        zwlr_virtual_pointer_v1_frame(m_device);
        settle();
        if (i + 1 < times)
            QThread::msleep(40);
    }
}

void WaylandPointer::scroll(int horizontal, int vertical) {
    if (!ensureDevice())
        return;
    zwlr_virtual_pointer_v1_axis_source(m_device, WL_POINTER_AXIS_SOURCE_WHEEL);
    if (vertical) {
        zwlr_virtual_pointer_v1_axis_discrete(m_device, now(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                                              wl_fixed_from_int(vertical * kNotchValue), vertical);
    }
    if (horizontal) {
        zwlr_virtual_pointer_v1_axis_discrete(m_device, now(), WL_POINTER_AXIS_HORIZONTAL_SCROLL,
                                              wl_fixed_from_int(horizontal * kNotchValue), horizontal);
    }
    zwlr_virtual_pointer_v1_frame(m_device);
    wl_display_flush(m_display);
}
