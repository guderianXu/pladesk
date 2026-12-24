#pragma once

#include "AgentInputProtocol.h"

#include <QString>

#include <array>
#include <cstdint>
#include <memory>

namespace remote::agent {

enum class AgentInputBackend : std::uint8_t {
    Unsupported,
    X11,
    WaylandPortal,
    Windows,
    ControllerOnly,
};

enum AgentInputCapability : std::uint32_t {
    AgentInputCanPointerMove = 1U << 0,
    AgentInputCanPointerButtons = 1U << 1,
    AgentInputCanWheel = 1U << 2,
    AgentInputCanKeys = 1U << 3,
    AgentInputCanText = 1U << 4,
};

struct AgentInputBackendInfo {
    AgentInputBackend backend = AgentInputBackend::Unsupported;
    std::uint32_t capabilities = 0;
    QString error;
};

struct AgentInputInjectionResult {
    bool accepted = false;
    AgentInputBackend backend = AgentInputBackend::Unsupported;
    std::uint32_t capabilities = 0;
    QString error;
};

// A live Winlogon bridge is kept ready while the ordinary Default desktop is
// active. Its existence alone must therefore never redirect normal RDP/local
// input away from the visible desktop.
struct AgentWindowsInputRoutingPolicy final {
    [[nodiscard]] static constexpr bool useSecureBridge(bool bridgeAvailable,
                                                        bool inputDesktopKnown,
                                                        bool inputDesktopDefault) noexcept {
        return bridgeAvailable && (!inputDesktopKnown || !inputDesktopDefault);
    }
};

class AgentInputInjector {
  public:
    virtual ~AgentInputInjector() = default;

    AgentInputInjector(const AgentInputInjector &) = delete;
    AgentInputInjector &operator=(const AgentInputInjector &) = delete;

    [[nodiscard]] static std::unique_ptr<AgentInputInjector> createNative();
    [[nodiscard]] static AgentInputBackend nativePlatform() noexcept;
    [[nodiscard]] const AgentInputBackendInfo &backendInfo() const noexcept {
        return m_info;
    }
    [[nodiscard]] AgentInputInjectionResult inject(const AgentInputMessage &message);
    [[nodiscard]] AgentInputInjectionResult releaseAll();
    [[nodiscard]] bool hasPressedInput() const noexcept;

  protected:
    explicit AgentInputInjector(AgentInputBackendInfo info);
    [[nodiscard]] virtual AgentInputInjectionResult
    injectNative(const AgentInputMessage &message) = 0;
    [[nodiscard]] AgentInputInjectionResult result(bool accepted, QString error = {}) const;

    AgentInputBackendInfo m_info;

  private:
    [[nodiscard]] bool supports(const AgentInputMessage &message) const noexcept;
    void updatePressedState(const AgentInputMessage &message) noexcept;

    std::array<bool, 0xe8> m_pressedKeys{};
    std::uint8_t m_pressedButtons = 0;
    std::uint16_t m_lastPointerX = 0;
    std::uint16_t m_lastPointerY = 0;
};

} // namespace remote::agent
