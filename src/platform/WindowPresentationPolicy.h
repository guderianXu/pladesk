#pragma once

#include <QObject>
#include <QPointer>

#include <cstddef>

class QWindow;

namespace remote::platform {

// A single hardware GPU and a single screen are the only topology for which
// PlaDesk automatically opts into Vulkan. Multi-output and hybrid-GPU sessions
// keep Qt Quick on OpenGL, avoiding a Vulkan presentation path across outputs.
bool shouldPreferVulkan(int screenCount, std::size_t hardwareGpuCount);

// Qt 6.4's native Wayland/OpenGL path can present a black frame on NVIDIA
// multi-output desktops. The XWayland/OpenGL path is selected only when both
// outputs and a usable XWayland display are present, with no user override.
bool shouldUseXWaylandPresentation(bool isWaylandSession, bool hasXWaylandDisplay,
                                  bool hasNvidiaDriver, int outputCount,
                                  bool hasGraphicsOverride);

// Call before constructing any Qt Quick windows. Wayland has no EWMH
// bypass-compositor hint; an alpha-capable surface keeps fullscreen video on
// the compositor path instead of opaque direct scanout.
void prepareWindowPresentation();

// QtWayland's EGL decorations cannot be used with a Vulkan swapchain: its
// input path subtracts decoration margins that Vulkan does not paint.
bool usesClientWindowChrome();

// Full-screen remote video surfaces should remain compositor-managed. On X11
// this prevents focus changes from repeatedly entering/leaving unredirected
// full-screen presentation, which can modeset or blank mixed-GPU displays.
// On Wayland, validates the surface format prepared before window creation.
bool keepWindowComposited(QWindow *window);

// Mutter treats an undecorated legacy XWayland window resized to exactly one
// monitor as a native fullscreen request. Mark our custom-chrome window as
// client-side decorated so its borderless monitor-sized state stays windowed.
// Call only for the NVIDIA multi-output XWayland presentation path.
bool markWindowClientSideDecorated(QWindow *window);

// Mutter constrains ordinary XWayland windows to _NET_WORKAREA, while an
// override-redirect window is positioned in physical compositor coordinates
// on mixed-scale multi-output desktops. A managed DOCK window without a strut
// avoids both behaviours: it may cover the selected output and still keeps
// normal focus/minimize semantics. This controller owns the temporary EWMH
// type transition used by PlaDesk's XWayland compatibility fullscreen.
class WindowPresentationController final : public QObject {
    Q_OBJECT

public:
    explicit WindowPresentationController(QObject *parent = nullptr);

    void setWindow(QWindow *window);
    QWindow *window() const;

    Q_INVOKABLE bool setDockPresentation(bool enabled);
    bool dockPresentation() const;

private:
    bool applyDockPresentation();

    QPointer<QWindow> window_;
    bool dockPresentation_ = false;
};

} // namespace remote::platform
