#include "rdp/DisplayLayoutRequestGate.h"

namespace remote {

void DisplayLayoutRequestGate::initialize(const RemoteDisplayLayout applied) noexcept
{
    m_applied = applied;
    m_requested = applied;
    m_lastTransmitted.reset();
    m_pending = false;
}

void DisplayLayoutRequestGate::request(const RemoteDisplayLayout requested) noexcept
{
    if (requested != m_requested)
        m_lastTransmitted.reset();
    m_requested = requested;
    m_pending = requested != m_applied;
}

bool DisplayLayoutRequestGate::shouldTransmit() const noexcept
{
    return m_pending
        && (!m_lastTransmitted.has_value() || *m_lastTransmitted != m_requested);
}

void DisplayLayoutRequestGate::markTransmitted() noexcept
{
    if (m_pending)
        m_lastTransmitted = m_requested;
}

void DisplayLayoutRequestGate::markApplied(const RemoteDisplayLayout applied) noexcept
{
    m_applied = applied;
    // A DesktopResize callback is the server's response to the outstanding
    // layout. Whether it accepted or clamped the values, do not automatically
    // resubmit the same request and enter a reactivation loop.
    m_pending = false;
}

void DisplayLayoutRequestGate::resetTransport() noexcept
{
    // A genuinely interrupted transport may need to send a still-pending
    // request again after the dynamic channel is recreated.
    if (m_pending)
        m_lastTransmitted.reset();
}

} // namespace remote
