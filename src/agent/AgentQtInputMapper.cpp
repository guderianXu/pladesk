#include "AgentQtInputMapper.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace remote::agent {
namespace {

constexpr std::int64_t AngleDetent = 120;
constexpr std::int64_t PixelDetent = 40;
constexpr std::int64_t MaximumPixelRemainder =
    PixelDetent * AgentInputProtocol::MaximumWheelDetents;

bool oppositeSigns(const std::int64_t first, const std::int64_t second) {
    return (first < 0 && second > 0) || (first > 0 && second < 0);
}

std::int16_t consumeDetents(std::int64_t &remainder, const std::int64_t delta,
                            const std::int64_t unit, const bool capRemainder) {
    if (delta == 0)
        return 0;
    if (oppositeSigns(remainder, delta))
        remainder = 0;
    remainder += delta;
    const auto maximumRemainder = capRemainder
                                      ? MaximumPixelRemainder
                                      : AngleDetent * AgentInputProtocol::MaximumWheelDetents;
    remainder = std::clamp(remainder, -maximumRemainder, maximumRemainder);
    const auto detents = remainder / unit;
    const auto capped = std::clamp<std::int64_t>(
        detents, -AgentInputProtocol::MaximumWheelDetents,
        AgentInputProtocol::MaximumWheelDetents);
    remainder -= capped * unit;
    return static_cast<std::int16_t>(capped);
}

std::optional<AgentPointerButton> button(Qt::MouseButton value) {
    switch (value) {
    case Qt::LeftButton: return AgentPointerButton::Primary;
    case Qt::MiddleButton: return AgentPointerButton::Middle;
    case Qt::RightButton: return AgentPointerButton::Secondary;
    case Qt::BackButton: return AgentPointerButton::Back;
    case Qt::ForwardButton: return AgentPointerButton::Forward;
    default: return std::nullopt;
    }
}

std::uint8_t buttonMask(const Qt::MouseButtons buttons) {
    std::uint8_t result = 0;
    if (buttons.testFlag(Qt::LeftButton)) result |= 1U << 0;
    if (buttons.testFlag(Qt::MiddleButton)) result |= 1U << 1;
    if (buttons.testFlag(Qt::RightButton)) result |= 1U << 2;
    if (buttons.testFlag(Qt::BackButton)) result |= 1U << 3;
    if (buttons.testFlag(Qt::ForwardButton)) result |= 1U << 4;
    return result;
}

bool scanIs(const std::uint32_t scan, const std::uint32_t value) {
    // Qt supplies platform-native scan codes. These set-1 values distinguish physical sides
    // only when the extended value is explicitly present; an unextended scan is ambiguous.
    return scan == value;
}

} // namespace

std::optional<AgentWheelInput>
AgentQtWheelMapper::consume(const QPoint &angleDelta, const QPoint &pixelDelta,
                            const std::uint16_t x, const std::uint16_t y) {
    AgentWheelInput result;
    result.x = x;
    result.y = y;
    if (!angleDelta.isNull()) {
        // angleDelta is the authoritative physical-wheel measure when supplied by Qt.
        m_pixelHorizontal = 0;
        m_pixelVertical = 0;
        result.horizontal = consumeDetents(m_angleHorizontal, angleDelta.x(), AngleDetent, false);
        result.vertical = consumeDetents(m_angleVertical, angleDelta.y(), AngleDetent, false);
    } else if (!pixelDelta.isNull()) {
        result.horizontal = consumeDetents(m_pixelHorizontal, pixelDelta.x(), PixelDetent, true);
        result.vertical = consumeDetents(m_pixelVertical, pixelDelta.y(), PixelDetent, true);
    } else {
        return std::nullopt;
    }
    if (result.horizontal == 0 && result.vertical == 0)
        return std::nullopt;
    return result;
}

void AgentQtWheelMapper::reset() noexcept {
    m_angleHorizontal = 0;
    m_angleVertical = 0;
    m_pixelHorizontal = 0;
    m_pixelVertical = 0;
}

std::optional<std::uint16_t>
AgentQtInputMapper::usbHidUsage(const int qtKey, const Qt::KeyboardModifiers modifiers,
                                const std::uint32_t nativeScanCode) {
    const bool keypad = modifiers.testFlag(Qt::KeypadModifier);
    if (!keypad && qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z)
        return static_cast<std::uint16_t>(0x04 + qtKey - Qt::Key_A);
    if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9) {
        if (keypad)
            return static_cast<std::uint16_t>(qtKey == Qt::Key_0 ? 0x62 : 0x58 + qtKey - Qt::Key_0);
        return static_cast<std::uint16_t>(qtKey == Qt::Key_0 ? 0x27 : 0x1e + qtKey - Qt::Key_1);
    }
    if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F12)
        return static_cast<std::uint16_t>(0x3a + qtKey - Qt::Key_F1);
    if (qtKey >= Qt::Key_F13 && qtKey <= Qt::Key_F24)
        return static_cast<std::uint16_t>(0x68 + qtKey - Qt::Key_F13);
    switch (qtKey) {
    case Qt::Key_Escape: return 0x29;
    case Qt::Key_Tab: return 0x2b;
    case Qt::Key_Backspace: return 0x2a;
    case Qt::Key_Return:
    case Qt::Key_Enter: return keypad || scanIs(nativeScanCode, 0x11c) ? 0x58 : 0x28;
    case Qt::Key_Space: return 0x2c;
    case Qt::Key_Minus: return keypad ? 0x56 : 0x2d;
    case Qt::Key_Equal: return 0x2e;
    case Qt::Key_BracketLeft: return 0x2f;
    case Qt::Key_BracketRight: return 0x30;
    case Qt::Key_Backslash: return 0x31;
    case Qt::Key_Semicolon: return 0x33;
    case Qt::Key_Apostrophe: return 0x34;
    case Qt::Key_QuoteLeft: return 0x35;
    case Qt::Key_Comma: return 0x36;
    case Qt::Key_Period: return keypad ? 0x63 : 0x37;
    case Qt::Key_Slash: return keypad ? 0x54 : 0x38;
    case Qt::Key_Asterisk: return keypad ? std::optional<std::uint16_t>(0x55) : std::nullopt;
    case Qt::Key_Plus: return keypad ? std::optional<std::uint16_t>(0x57) : std::nullopt;
    case Qt::Key_CapsLock: return 0x39;
    case Qt::Key_Print: return 0x46;
    case Qt::Key_ScrollLock: return 0x47;
    case Qt::Key_Pause: return 0x48;
    case Qt::Key_Insert: return keypad ? 0x62 : 0x49;
    case Qt::Key_Home: return keypad ? 0x5f : 0x4a;
    case Qt::Key_PageUp: return keypad ? 0x61 : 0x4b;
    case Qt::Key_Delete: return keypad ? 0x63 : 0x4c;
    case Qt::Key_End: return keypad ? 0x59 : 0x4d;
    case Qt::Key_PageDown: return keypad ? 0x5b : 0x4e;
    case Qt::Key_Right: return keypad ? 0x5e : 0x4f;
    case Qt::Key_Left: return keypad ? 0x5c : 0x50;
    case Qt::Key_Down: return keypad ? 0x5a : 0x51;
    case Qt::Key_Up: return keypad ? 0x60 : 0x52;
    case Qt::Key_NumLock: return 0x53;
    case Qt::Key_Control: return scanIs(nativeScanCode, 0x11d) ? 0xe4 : 0xe0;
    case Qt::Key_Shift: return scanIs(nativeScanCode, 0x36) ? 0xe5 : 0xe1;
    case Qt::Key_Alt:
    case Qt::Key_AltGr: return scanIs(nativeScanCode, 0x138) ? 0xe6 : 0xe2;
    case Qt::Key_Meta: return scanIs(nativeScanCode, 0x15c) ? 0xe7 : 0xe3;
    // QtWayland reports the Linux Super key directly, not necessarily Meta.
    case Qt::Key_Super_L: return 0xe3;
    case Qt::Key_Super_R: return 0xe7;
    default: return std::nullopt;
    }
}

std::uint16_t AgentQtInputMapper::modifierMask(const Qt::KeyboardModifiers modifiers,
                                                const int qtKey,
                                                const std::uint32_t nativeScanCode) {
    std::uint16_t result = 0;
    if (modifiers.testFlag(Qt::ControlModifier)) result |= AgentModifierLeftControl;
    if (modifiers.testFlag(Qt::ShiftModifier)) result |= AgentModifierLeftShift;
    if (modifiers.testFlag(Qt::AltModifier)) result |= AgentModifierLeftAlt;
    if (modifiers.testFlag(Qt::MetaModifier)) result |= AgentModifierLeftGui;
    const auto usage = usbHidUsage(qtKey, modifiers, nativeScanCode);
    if (usage && *usage >= 0xe0 && *usage <= 0xe7) {
        const auto bit = static_cast<std::uint16_t>(1U << (*usage - 0xe0));
        const auto group = static_cast<std::uint16_t>(
            *usage == 0xe0 || *usage == 0xe4 ? AgentModifierLeftControl | AgentModifierRightControl :
            *usage == 0xe1 || *usage == 0xe5 ? AgentModifierLeftShift | AgentModifierRightShift :
            *usage == 0xe2 || *usage == 0xe6 ? AgentModifierLeftAlt | AgentModifierRightAlt :
                                                AgentModifierLeftGui | AgentModifierRightGui);
        result = static_cast<std::uint16_t>((result & ~group) | bit);
    }
    return result;
}

std::optional<AgentKeyInput>
AgentQtInputMapper::keyInput(const int qtKey, const Qt::KeyboardModifiers modifiers,
                             const std::uint32_t nativeScanCode, const bool pressed,
                             const bool autoRepeat) {
    const auto usage = usbHidUsage(qtKey, modifiers, nativeScanCode);
    if (!usage)
        return std::nullopt;
    return AgentKeyInput{*usage, modifierMask(modifiers, qtKey, nativeScanCode),
                         autoRepeat ? AgentKeyAction::Repeat
                                    : (pressed ? AgentKeyAction::Press : AgentKeyAction::Release)};
}

std::optional<AgentPointerMoveInput>
AgentQtInputMapper::normalizedPoint(const QPointF &point, const QRectF &contentRect) {
    if (!std::isfinite(point.x()) || !std::isfinite(point.y()) || !std::isfinite(contentRect.x()) ||
        !std::isfinite(contentRect.y()) || !std::isfinite(contentRect.width()) ||
        !std::isfinite(contentRect.height()) || contentRect.width() <= 0 ||
        contentRect.height() <= 0 || point.x() < contentRect.left() ||
        point.y() < contentRect.top() || point.x() > contentRect.right() ||
        point.y() > contentRect.bottom())
        return std::nullopt;
    const auto coordinate = [](const qreal value, const qreal origin, const qreal extent) {
        if (value == origin + extent)
            return static_cast<std::uint16_t>(65535);
        return static_cast<std::uint16_t>(std::llround((value - origin) * 65535.0 / extent));
    };
    return AgentPointerMoveInput{coordinate(point.x(), contentRect.left(), contentRect.width()),
                                 coordinate(point.y(), contentRect.top(), contentRect.height())};
}

std::optional<AgentPointerButtonInput>
AgentQtInputMapper::pointerButton(const Qt::MouseButton changedButton,
                                  const Qt::MouseButtons currentButtons, const bool pressed,
                                  const std::uint16_t x, const std::uint16_t y) {
    const auto mapped = button(changedButton);
    if (!mapped)
        return std::nullopt;
    const auto bit = static_cast<std::uint8_t>(*mapped) - 1;
    auto mask = buttonMask(currentButtons);
    if (pressed)
        mask |= static_cast<std::uint8_t>(1U << bit);
    else
        mask &= static_cast<std::uint8_t>(~(1U << bit));
    return AgentPointerButtonInput{*mapped,
                                   pressed ? AgentButtonAction::Press : AgentButtonAction::Release,
                                   mask, x, y};
}

std::optional<AgentTextInput> AgentQtInputMapper::committedText(const QString &text) {
    return committedUtf8(text.toUtf8());
}

std::optional<AgentTextInput> AgentQtInputMapper::committedUtf8(const QByteArray &utf8) {
    AgentInputMessage message;
    message.type = AgentInputType::Text;
    message.sequence = 1;
    message.text.utf8 = utf8;
    if (!AgentInputProtocol::encode(message))
        return std::nullopt;
    return AgentTextInput{utf8};
}

AgentInputMessage AgentQtInputMapper::releaseAll(const std::uint64_t sequence) {
    AgentInputMessage message;
    message.type = AgentInputType::ReleaseAll;
    message.sequence = sequence;
    return message;
}

} // namespace remote::agent
