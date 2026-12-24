#pragma once

#include "platform/WindowsVirtualDisplayProtocol.h"

#include <QList>
#include <QSize>
#include <QString>

#include <optional>

namespace remote::platform {

// Application-side contract for the separately installed, signed IddCx/UMDF
// package. Merely compiling this client never advertises virtual-display
// support; availability requires a present device interface and a validated
// protocol response from the driver.
class WindowsVirtualDisplayClient final {
  public:
    WindowsVirtualDisplayClient();
    ~WindowsVirtualDisplayClient();

    WindowsVirtualDisplayClient(const WindowsVirtualDisplayClient &) = delete;
    WindowsVirtualDisplayClient &operator=(const WindowsVirtualDisplayClient &) = delete;

    [[nodiscard]] bool available() const noexcept;
    [[nodiscard]] QList<WindowsVirtualDisplayModeWire> modes() const;
    [[nodiscard]] std::optional<WindowsVirtualDisplayModeWire> activeMode() const noexcept;
    [[nodiscard]] std::optional<WindowsVirtualDisplayModeWire>
    selectMode(int width, int height, int dpiScale, int maximumRefreshHz) const noexcept;
    [[nodiscard]] QSize activeSize() const noexcept;
    [[nodiscard]] QString diagnostic() const;
    bool refresh();
    bool activate(WindowsVirtualDisplayModeWire mode);
    bool deactivate();

  private:
    bool setMode(bool enabled, WindowsVirtualDisplayModeWire mode);
    void close();
    void *m_device = nullptr;
    WindowsVirtualDisplayCapabilitiesWire m_capabilities{};
    QString m_diagnostic;
};

} // namespace remote::platform
