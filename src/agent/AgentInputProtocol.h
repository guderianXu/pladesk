#pragma once

#include <QByteArray>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace remote::agent {

// The wire key code is a USB HID Usage ID from the Keyboard/Keypad page (0x07).
enum class AgentInputType : std::uint8_t {
    PointerMove = 1,
    PointerButton = 2,
    Wheel = 3,
    Key = 4,
    Text = 5,
    ReleaseAll = 6,
};

enum class AgentPointerButton : std::uint8_t {
    Primary = 1,
    Middle = 2,
    Secondary = 3,
    Back = 4,
    Forward = 5,
};

enum class AgentButtonAction : std::uint8_t { Release = 0, Press = 1 };
enum class AgentKeyAction : std::uint8_t { Release = 0, Press = 1, Repeat = 2 };

enum AgentInputModifier : std::uint16_t {
    AgentModifierLeftControl = 1U << 0,
    AgentModifierLeftShift = 1U << 1,
    AgentModifierLeftAlt = 1U << 2,
    AgentModifierLeftGui = 1U << 3,
    AgentModifierRightControl = 1U << 4,
    AgentModifierRightShift = 1U << 5,
    AgentModifierRightAlt = 1U << 6,
    AgentModifierRightGui = 1U << 7,
};

struct AgentPointerMoveInput {
    std::uint16_t x = 0;
    std::uint16_t y = 0;
};

struct AgentPointerButtonInput {
    AgentPointerButton button = AgentPointerButton::Primary;
    AgentButtonAction action = AgentButtonAction::Release;
    std::uint8_t buttons = 0; // Bit 0..4: Primary, Middle, Secondary, Back, Forward.
    std::uint16_t x = 0;
    std::uint16_t y = 0;
};

struct AgentWheelInput {
    std::int16_t horizontal = 0; // Signed wheel detents.
    std::int16_t vertical = 0;   // Signed wheel detents.
    std::uint16_t x = 0;
    std::uint16_t y = 0;
};

struct AgentKeyInput {
    std::uint16_t usage = 0; // USB HID Keyboard/Keypad usage (page 0x07).
    std::uint16_t modifiers = 0;
    AgentKeyAction action = AgentKeyAction::Release;
};

struct AgentTextInput {
    QByteArray utf8; // Committed text, never key-composition commands.
};

struct AgentInputMessage {
    AgentInputType type = AgentInputType::ReleaseAll;
    std::uint64_t sequence = 0;
    AgentPointerMoveInput pointerMove;
    AgentPointerButtonInput pointerButton;
    AgentWheelInput wheel;
    AgentKeyInput key;
    AgentTextInput text;
};

namespace AgentInputProtocol {

inline constexpr std::array<std::uint8_t, 4> Magic{'A', 'I', 'P', '1'};
inline constexpr std::uint8_t Version = 1;
inline constexpr std::size_t WireHeaderSize = 32;
inline constexpr std::size_t MaximumMessageBytes = 4 * 1024;
inline constexpr std::size_t MaximumTextBytes = 1024;
inline constexpr std::int16_t MaximumWheelDetents = 120;
inline constexpr std::uint16_t MaximumModifiers = 0xff;
inline constexpr std::uint8_t MaximumButtonMask = 0x1f;
inline constexpr std::uint32_t MaximumEventsPerSecond = 240;
inline constexpr std::uint32_t MaximumWheelEventsPerSecond = 60;
inline constexpr std::uint32_t MaximumTextEventsPerSecond = 20;

// Header: magic[4] "AIP1", version, type, u16 header length, u64 sequence,
// u64 reserved (zero), u16 payload length, u16 flags (zero), u32 reserved (zero).
[[nodiscard]] std::optional<QByteArray> encode(const AgentInputMessage &message);
[[nodiscard]] std::optional<AgentInputMessage> decode(const QByteArray &wire);

} // namespace AgentInputProtocol

enum class AgentInputReceiveResult : std::uint8_t {
    Accepted,
    Duplicate,
    Stale,
    RateLimited,
    Rejected,
};

// This is deliberately allocation-free state: one ordered reliable channel needs no queue.
class AgentInputReceiver final {
  public:
    [[nodiscard]] AgentInputReceiveResult ingest(const QByteArray &wire,
                                                 std::uint64_t nowMilliseconds,
                                                 AgentInputMessage *message = nullptr);
    void reset() noexcept;
    [[nodiscard]] std::uint64_t lastSequence() const noexcept { return m_lastSequence; }

  private:
    std::uint64_t m_lastSequence = 0;
    std::uint64_t m_windowStartMilliseconds = 0;
    bool m_hasRateWindow = false;
    std::uint32_t m_eventsInWindow = 0;
    std::uint32_t m_wheelEventsInWindow = 0;
    std::uint32_t m_textEventsInWindow = 0;
};

} // namespace remote::agent
