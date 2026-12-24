#pragma once

#include <QByteArray>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace remote::agent {

enum class AgentGamepadMessageType : std::uint8_t { State = 1, Feedback = 2, ReleaseAll = 3 };

struct AgentGamepadState {
    std::uint8_t slot = 0;
    bool connected = false;
    std::uint32_t buttons = 0;
    std::uint8_t leftTrigger = 0;
    std::uint8_t rightTrigger = 0;
    std::int16_t leftX = 0;
    std::int16_t leftY = 0;
    std::int16_t rightX = 0;
    std::int16_t rightY = 0;
};

struct AgentGamepadFeedback {
    std::uint8_t slot = 0;
    std::uint16_t lowFrequencyMotor = 0;
    std::uint16_t highFrequencyMotor = 0;
    std::uint16_t durationMilliseconds = 0;
};

struct AgentGamepadMessage {
    AgentGamepadMessageType type = AgentGamepadMessageType::ReleaseAll;
    std::uint64_t sequence = 0;
    std::uint8_t slot = 0;
    AgentGamepadState state;
    AgentGamepadFeedback feedback;
};

namespace AgentGamepadProtocol {

inline constexpr std::array<std::uint8_t, 4> Magic{'A', 'G', 'P', '1'};
inline constexpr std::uint8_t Version = 1;
inline constexpr std::uint8_t MaximumSlots = 4;
inline constexpr std::size_t WireSize = 40;
inline constexpr std::uint32_t MaximumMessagesPerSecondPerSlot = 500;
inline constexpr std::uint16_t MaximumFeedbackDurationMilliseconds = 10'000;

// Fixed-size datagrams are intentionally small enough to remain one SCTP message.
// All integers are network byte order. Reserved bytes must be zero.
[[nodiscard]] std::optional<QByteArray> encode(const AgentGamepadMessage &message);
[[nodiscard]] std::optional<AgentGamepadMessage> decode(const QByteArray &wire);

} // namespace AgentGamepadProtocol

enum class AgentGamepadReceiveResult : std::uint8_t {
    Accepted,
    Duplicate,
    Stale,
    RateLimited,
    Rejected,
};

// The gamepad DataChannel is unordered. Sequence/rate state is therefore kept
// independently per slot so one busy controller cannot starve another.
class AgentGamepadReceiver final {
  public:
    [[nodiscard]] AgentGamepadReceiveResult ingest(const QByteArray &wire,
                                                   std::uint64_t nowMilliseconds,
                                                   AgentGamepadMessage *message = nullptr);
    void reset() noexcept;

  private:
    struct SlotState {
        std::uint64_t lastSequence = 0;
        std::uint64_t windowStartMilliseconds = 0;
        std::uint32_t messagesInWindow = 0;
        bool hasRateWindow = false;
    };
    std::array<SlotState, AgentGamepadProtocol::MaximumSlots> m_slots{};
};

} // namespace remote::agent
