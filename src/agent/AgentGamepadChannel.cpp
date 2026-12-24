#include "AgentGamepadChannel.h"

#include <chrono>
#include <limits>

namespace remote::agent {

AgentGamepadChannel::AgentGamepadChannel(const AgentPeerRole role, QObject *parent)
    : QObject(parent), m_role(role) {
    if (m_role == AgentPeerRole::Controller)
        m_source = AgentGamepadSource::createNative();
    else
        m_sink = AgentGamepadSink::createNative();
    m_pollTimer.setInterval(8); // 125 Hz: below protocol limit and common USB polling rates.
    m_pollTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_pollTimer, &QTimer::timeout, this, &AgentGamepadChannel::poll);
}

AgentGamepadChannel::~AgentGamepadChannel() {
    detachTransport();
}

void AgentGamepadChannel::attachTransport(AgentTransport *transport) {
    detachTransport();
    if (!transport)
        return;
    m_transport = transport;
    m_receiver.reset();
    m_sequences = {1, 1, 1, 1};
    m_lastStates = {};
    m_lastSentAt = {};
    m_messageConnection = connect(transport, &AgentTransport::gamepadMessage, this,
                                  &AgentGamepadChannel::process);
    m_stateConnection = connect(transport, &AgentTransport::stateChanged, this,
                                [this](const AgentTransport::State state) {
                                    if (state == AgentTransport::State::Connected)
                                        m_pollTimer.start();
                                    else if (state == AgentTransport::State::Disconnected ||
                                             state == AgentTransport::State::Failed ||
                                             state == AgentTransport::State::Closed)
                                        releaseAll();
                                });
    m_destroyedConnection = connect(transport, &QObject::destroyed, this, [this] {
        m_transport = nullptr;
        releaseAll();
    });
    if (transport->state() == AgentTransport::State::Connected)
        m_pollTimer.start();
    const auto details = m_source ? m_source->info() : m_sink->info();
    if (!details.available && !details.error.isEmpty())
        emit diagnostic(details.error);
    emit availabilityChanged();
}

void AgentGamepadChannel::detachTransport() {
    if (m_transport && m_role == AgentPeerRole::Controller &&
        m_transport->state() == AgentTransport::State::Connected) {
        for (std::uint8_t slot = 0; slot < 4; ++slot)
            sendRelease(slot);
    }
    releaseAll();
    disconnect(m_messageConnection);
    disconnect(m_stateConnection);
    disconnect(m_destroyedConnection);
    m_messageConnection = {};
    m_stateConnection = {};
    m_destroyedConnection = {};
    m_transport = nullptr;
    m_receiver.reset();
}

bool AgentGamepadChannel::available() const {
    return m_source ? m_source->info().available : m_sink && m_sink->info().available;
}

QString AgentGamepadChannel::backendName() const {
    return m_source ? m_source->info().name : m_sink ? m_sink->info().name : QString{};
}

QString AgentGamepadChannel::backendError() const {
    return m_source ? m_source->info().error : m_sink ? m_sink->info().error : QString{};
}

void AgentGamepadChannel::poll() {
    if (!m_transport || m_transport->state() != AgentTransport::State::Connected)
        return;
    if (m_role == AgentPeerRole::Controller && m_source) {
        const auto now = steadyMilliseconds();
        const auto states = m_source->poll();
        for (std::uint8_t slot = 0; slot < states.size(); ++slot) {
            if (!states[slot])
                continue;
            const bool changed = !m_lastStates[slot] ||
                                 !sameState(*m_lastStates[slot], *states[slot]);
            const bool keepAlive = now - m_lastSentAt[slot] >= 1000;
            if (changed || keepAlive) {
                sendState(*states[slot]);
                m_lastStates[slot] = states[slot];
                m_lastSentAt[slot] = now;
            }
        }
    } else if (m_sink) {
        for (const auto &feedback : m_sink->takeFeedback()) {
            AgentGamepadMessage message;
            message.type = AgentGamepadMessageType::Feedback;
            message.slot = feedback.slot;
            message.sequence = allocateSequence(feedback.slot);
            message.feedback = feedback;
            if (message.sequence != 0) {
                if (const auto wire = AgentGamepadProtocol::encode(message))
                    static_cast<void>(m_transport->sendGamepad(feedback.slot, *wire));
            }
        }
    }
}

void AgentGamepadChannel::process(const QByteArray &wire) {
    AgentGamepadMessage message;
    const auto result = m_receiver.ingest(wire, steadyMilliseconds(), &message);
    if (result != AgentGamepadReceiveResult::Accepted)
        return;
    if (m_role == AgentPeerRole::Controller) {
        if (message.type == AgentGamepadMessageType::Feedback && m_source)
            m_source->applyFeedback(message.feedback);
        return;
    }
    if (!m_sink)
        return;
    if (message.type == AgentGamepadMessageType::ReleaseAll) {
        AgentGamepadState released;
        released.slot = message.slot;
        released.connected = false;
        QString ignored;
        static_cast<void>(m_sink->apply(released, &ignored));
        return;
    }
    if (message.type != AgentGamepadMessageType::State)
        return;
    QString error;
    if (!m_sink->apply(message.state, &error) && !error.isEmpty() && error != m_lastDiagnostic) {
        m_lastDiagnostic = error;
        emit diagnostic(error);
        emit availabilityChanged();
    }
}

void AgentGamepadChannel::sendState(const AgentGamepadState &state) {
    if (!m_transport || state.slot >= 4)
        return;
    AgentGamepadMessage message;
    message.type = AgentGamepadMessageType::State;
    message.slot = state.slot;
    message.sequence = allocateSequence(state.slot);
    message.state = state;
    if (message.sequence == 0)
        return;
    if (const auto wire = AgentGamepadProtocol::encode(message))
        static_cast<void>(m_transport->sendGamepad(state.slot, *wire));
}

void AgentGamepadChannel::sendRelease(const std::uint8_t slot) {
    if (!m_transport)
        return;
    AgentGamepadMessage message;
    message.type = AgentGamepadMessageType::ReleaseAll;
    message.slot = slot;
    message.sequence = allocateSequence(slot);
    if (message.sequence == 0)
        return;
    if (const auto wire = AgentGamepadProtocol::encode(message))
        static_cast<void>(m_transport->sendGamepad(slot, *wire));
}

void AgentGamepadChannel::releaseAll() {
    m_pollTimer.stop();
    if (m_source) {
        for (std::uint8_t slot = 0; slot < 4; ++slot)
            m_source->applyFeedback({slot, 0, 0, 0});
    }
    if (m_sink)
        m_sink->releaseAll();
    m_lastStates = {};
    m_lastSentAt = {};
}

std::uint64_t AgentGamepadChannel::allocateSequence(const std::uint8_t slot) {
    if (slot >= m_sequences.size() || m_sequences[slot] == 0 ||
        m_sequences[slot] == std::numeric_limits<std::uint64_t>::max())
        return 0;
    return m_sequences[slot]++;
}

std::uint64_t AgentGamepadChannel::steadyMilliseconds() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool AgentGamepadChannel::sameState(const AgentGamepadState &left,
                                    const AgentGamepadState &right) noexcept {
    return left.slot == right.slot && left.connected == right.connected &&
           left.buttons == right.buttons && left.leftTrigger == right.leftTrigger &&
           left.rightTrigger == right.rightTrigger && left.leftX == right.leftX &&
           left.leftY == right.leftY && left.rightX == right.rightX &&
           left.rightY == right.rightY;
}

} // namespace remote::agent
