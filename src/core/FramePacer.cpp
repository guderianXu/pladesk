#include "core/FramePacer.h"

#include <limits>

namespace remote {

void FramePacer::start(const AttemptId attempt) noexcept
{
    m_active = true;
    m_hasPresented = false;
    m_hasPendingFrame = false;
    m_attempt = attempt;
    m_scheduledTicket = 0;
    m_deadline = TimePoint{};
}

void FramePacer::stop() noexcept
{
    m_active = false;
    m_hasPresented = false;
    m_hasPendingFrame = false;
    m_attempt = 0;
    m_scheduledTicket = 0;
    m_deadline = TimePoint{};
}

FramePacer::Decision FramePacer::frameAvailable(const AttemptId attempt,
                                                const TimePoint now) noexcept
{
    if (!m_active || attempt != m_attempt)
        return ignore();

    // The producer owns a latest-frame mailbox. Repeated notifications merely
    // mean that the single pending presentation now refers to newer content.
    m_hasPendingFrame = true;

    if (!m_hasPresented || now >= m_deadline) {
        markPresented(now);
        return present();
    }

    // A wake is already targeting this deadline. In particular, do not move
    // the deadline when more frames arrive, or a steady burst could starve it.
    if (m_scheduledTicket != 0)
        return ignore();

    return schedule(m_deadline - now);
}

FramePacer::Decision FramePacer::wake(const AttemptId attempt,
                                      const Ticket ticket,
                                      const TimePoint now) noexcept
{
    if (!m_active || attempt != m_attempt || ticket == 0
        || ticket != m_scheduledTicket) {
        return ignore();
    }

    // Consume the ticket before making another decision. This isolates a new
    // schedule from duplicate delivery of the old timer callback.
    m_scheduledTicket = 0;

    if (!m_hasPendingFrame)
        return ignore();

    if (now < m_deadline)
        return schedule(m_deadline - now);

    // Re-anchor at the actual presentation time. A late timer must not cause a
    // series of immediate catch-up presentations for deadlines in the past.
    markPresented(now);
    return present();
}

FramePacer::Decision FramePacer::schedule(const Duration delay) noexcept
{
    m_scheduledTicket = issueTicket();
    return {Action::Schedule, delay, m_scheduledTicket};
}

FramePacer::Ticket FramePacer::issueTicket() noexcept
{
    if (m_lastIssuedTicket == std::numeric_limits<Ticket>::max())
        m_lastIssuedTicket = 0;

    ++m_lastIssuedTicket;
    return m_lastIssuedTicket;
}

void FramePacer::markPresented(const TimePoint now) noexcept
{
    const Duration period = framePeriod();
    if (!m_hasPresented) {
        m_deadline = now + period;
    } else {
        // Keep the cadence anchored to the original 60 Hz phase. Skip every
        // expired beat in one step, but never emit catch-up presentations.
        const auto elapsedPeriods = (now - m_deadline) / period;
        m_deadline += period * (elapsedPeriods + 1);
    }

    m_hasPresented = true;
    m_hasPendingFrame = false;
    m_scheduledTicket = 0;
}

} // namespace remote
