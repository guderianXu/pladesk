#pragma once

#include "AgentInputProtocol.h"

#include <QPoint>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <Qt>

#include <cstdint>
#include <optional>

namespace remote::agent {

class AgentQtWheelMapper final {
  public:
    [[nodiscard]] std::optional<AgentWheelInput>
    consume(const QPoint &angleDelta, const QPoint &pixelDelta, std::uint16_t x,
            std::uint16_t y);
    void reset() noexcept;

  private:
    std::int64_t m_angleHorizontal = 0;
    std::int64_t m_angleVertical = 0;
    std::int64_t m_pixelHorizontal = 0;
    std::int64_t m_pixelVertical = 0;
};

// Pure conversion layer between Qt event identity and AIP1's platform-independent HID wire
// identity. Callers retain their own focus/capture policy and never expose text in diagnostics.
class AgentQtInputMapper final {
  public:
    [[nodiscard]] static std::optional<std::uint16_t>
    usbHidUsage(int qtKey, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                std::uint32_t nativeScanCode = 0);
    [[nodiscard]] static std::uint16_t modifierMask(Qt::KeyboardModifiers modifiers,
                                                    int qtKey = Qt::Key_unknown,
                                                    std::uint32_t nativeScanCode = 0);
    [[nodiscard]] static std::optional<AgentKeyInput>
    keyInput(int qtKey, Qt::KeyboardModifiers modifiers, std::uint32_t nativeScanCode,
             bool pressed, bool autoRepeat);

    [[nodiscard]] static std::optional<AgentPointerMoveInput>
    normalizedPoint(const QPointF &point, const QRectF &contentRect);
    [[nodiscard]] static std::optional<AgentPointerButtonInput>
    pointerButton(Qt::MouseButton changedButton, Qt::MouseButtons currentButtons, bool pressed,
                  std::uint16_t x, std::uint16_t y);
    [[nodiscard]] static std::optional<AgentTextInput> committedText(const QString &text);
    [[nodiscard]] static std::optional<AgentTextInput> committedUtf8(const QByteArray &utf8);
    [[nodiscard]] static AgentInputMessage releaseAll(std::uint64_t sequence);
};

} // namespace remote::agent
