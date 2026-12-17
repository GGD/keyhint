#pragma once

#include "pointer.h"

struct wl_display;
struct wl_event_queue;
struct zwlr_virtual_pointer_manager_v1;
struct zwlr_virtual_pointer_v1;

// Drives the pointer through wlr-virtual-pointer, which Hyprland and the
// wlroots compositors offer: the same events a mouse would send.
class WaylandPointer : public Pointer {
public:
    WaylandPointer();
    ~WaylandPointer() override;

    bool available() override { return m_manager != nullptr; }
    void moveTo(const QPoint &position) override;
    void click(const QPoint &position, Button button, int times) override;
    void scroll(int horizontal, int vertical) override;

    // The manager's global, as the registry announces it. Public only so the
    // registry listener, which is plain C, can reach it.
    void bind(struct wl_registry *registry, quint32 name, quint32 version);

private:
    bool ensureDevice();
    void settle();

    wl_display *m_display = nullptr;
    wl_event_queue *m_queue = nullptr;
    zwlr_virtual_pointer_manager_v1 *m_manager = nullptr;
    zwlr_virtual_pointer_v1 *m_device = nullptr;
};
