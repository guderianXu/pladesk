#pragma once

#include <Qt>

#include <chrono>

namespace remote {

// CLIPRDR and keyboard input use separate RDP channels. A newly copied value
// must be acknowledged before its first paste key is sent, or the remote side
// can paste the previous clipboard contents. The deadline prevents a broken
// clipboard channel from permanently holding keyboard input.
class RdpClipboardPasteGate final {
  public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    static constexpr auto maximumWait = std::chrono::milliseconds(300);

    void noteKey(int key, bool pressed, bool clipboardListPending, TimePoint now) noexcept {
        if (key == Qt::Key_Control)
            m_controlHeld = pressed;
        if (!m_waiting && pressed && key == Qt::Key_V && m_controlHeld && clipboardListPending) {
            m_waiting = true;
            m_deadline = now + maximumWait;
        }
    }

    [[nodiscard]] bool waiting() const noexcept {
        return m_waiting;
    }

    [[nodiscard]] bool releaseIfReady(bool clipboardListPending, TimePoint now) noexcept {
        if (!m_waiting || (clipboardListPending && now < m_deadline))
            return false;
        m_waiting = false;
        return true;
    }

    void reset() noexcept {
        m_controlHeld = false;
        m_waiting = false;
        m_deadline = {};
    }

  private:
    bool m_controlHeld = false;
    bool m_waiting = false;
    TimePoint m_deadline{};
};

} // namespace remote
