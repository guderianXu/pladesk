#include "AgentInputChannel.h"

#include "AgentSessionProtocol.h"

#include <QMetaObject>

#include <chrono>
#include <limits>
#include <utility>

namespace remote::agent {

AgentInputChannel::AgentInputChannel(const AgentInputChannelRole role,
                                     std::unique_ptr<AgentInputInjector> injector, QObject *parent)
    : QObject(parent), m_role(role), m_injector(std::move(injector)) {}

AgentInputChannel::~AgentInputChannel() {
    detachTransport();
}

bool AgentInputChannel::isAttached() const noexcept {
    return m_attached;
}

void AgentInputChannel::attachTransport(AgentTransport *transport) {
    detachTransport();
    if (!transport) {
        emitDiagnostic(QStringLiteral("无法绑定空的 Agent 传输对象。"));
        return;
    }
    m_transport = transport;
    m_link.state = [transport] { return transport->state(); };
    m_link.sendControl = [transport](QByteArray payload) {
        return transport->sendControl(std::move(payload));
    };
    m_link.sendLatestControl = [transport](QByteArray payload) {
        return transport->sendLatestControl(std::move(payload));
    };
    m_attached = true;
    m_releaseAttempted = false;
    m_receiver.reset();
    m_nextSequence = 1;
    const auto generation = ++m_generation;
    m_controlConnection =
        connect(transport, &AgentTransport::controlMessage, this,
                [this, generation,
                 expected = QPointer<AgentTransport>(transport)](const QByteArray &payload) {
                    if (generation != m_generation || !m_attached || expected != m_transport)
                        return;
                    processControlMessage(payload);
                });
    m_stateConnection = connect(transport, &AgentTransport::stateChanged, this,
                                [this, generation](const AgentTransport::State state) {
                                    handleTransportState(generation, state);
                                });
    m_destroyedConnection = connect(transport, &QObject::destroyed, this,
                                    [this, generation] { handleTransportDestroyed(generation); });
}

void AgentInputChannel::attachLink(AgentInputChannelLink link) {
    detachTransport();
    if (!link.state || !link.sendControl) {
        emitDiagnostic(QStringLiteral("输入通道连接不完整。"));
        return;
    }
    if (!link.sendLatestControl)
        link.sendLatestControl = link.sendControl;
    m_link = std::move(link);
    m_attached = true;
    m_releaseAttempted = false;
    m_receiver.reset();
    m_nextSequence = 1;
    ++m_generation;
}

void AgentInputChannel::detachTransport() {
    if (!m_attached)
        return;
    terminateAttachment(m_generation, true);
}

bool AgentInputChannel::sendPointerMove(const std::uint16_t x, const std::uint16_t y) {
    AgentInputMessage message;
    message.type = AgentInputType::PointerMove;
    message.pointerMove = {x, y};
    return sendMessage(message, true);
}

bool AgentInputChannel::sendPointerButton(const AgentPointerButton button,
                                          const AgentButtonAction action,
                                          const std::uint8_t buttons, const std::uint16_t x,
                                          const std::uint16_t y) {
    AgentInputMessage message;
    message.type = AgentInputType::PointerButton;
    message.pointerButton = {button, action, buttons, x, y};
    return sendMessage(message);
}

bool AgentInputChannel::sendWheel(const std::int16_t horizontal, const std::int16_t vertical,
                                  const std::uint16_t x, const std::uint16_t y) {
    AgentInputMessage message;
    message.type = AgentInputType::Wheel;
    message.wheel = {horizontal, vertical, x, y};
    return sendMessage(message);
}

bool AgentInputChannel::sendKey(const std::uint16_t usbHidUsage, const std::uint16_t modifiers,
                                const AgentKeyAction action) {
    AgentInputMessage message;
    message.type = AgentInputType::Key;
    message.key = {usbHidUsage, modifiers, action};
    return sendMessage(message);
}

bool AgentInputChannel::sendText(QByteArray utf8) {
    AgentInputMessage message;
    message.type = AgentInputType::Text;
    message.text.utf8 = std::move(utf8);
    return sendMessage(message);
}

bool AgentInputChannel::sendReleaseAll() {
    AgentInputMessage message;
    message.type = AgentInputType::ReleaseAll;
    return sendMessage(message);
}

void AgentInputChannel::processControlMessage(const QByteArray &payload) {
    if (m_role != AgentInputChannelRole::Controlled || !m_attached)
        return;
    // Session capability envelopes share the authenticated control channel.
    // They are not input and have already passed the protocol's strict parser,
    // so do not turn a legitimate negotiation update into an input diagnostic.
    if (AgentSessionProtocol::decode(payload))
        return;
    AgentInputMessage message;
    const auto result = m_receiver.ingest(payload, steadyMilliseconds(), &message);
    if (result != AgentInputReceiveResult::Accepted) {
        emit messageRejected(result);
        return;
    }
    if (!m_injector) {
        emitDiagnostic(QStringLiteral("被控端输入通道没有可用的原生注入器。"));
        return;
    }
    const auto injected = m_injector->inject(message);
    if (!injected.accepted)
        emitDiagnostic(injected.error.isEmpty() ? QStringLiteral("原生输入注入失败。")
                                                : injected.error);
}

bool AgentInputChannel::sendMessage(AgentInputMessage message, const bool replaceable) {
    if (m_role != AgentInputChannelRole::Controller) {
        emitDiagnostic(QStringLiteral("只有控制端可以发送主机输入。"));
        return false;
    }
    if (!m_attached || !connected()) {
        emitDiagnostic(QStringLiteral("输入控制通道尚未连接。"));
        return false;
    }
    // Validate before reserving sequence space, so rejected local input cannot create gaps.
    message.sequence = 1;
    if (!AgentInputProtocol::encode(message)) {
        emitDiagnostic(QStringLiteral("已拒绝无效的输入命令。"));
        return false;
    }
    const auto sequence = allocateSequence();
    if (sequence == 0) {
        emitDiagnostic(
            QStringLiteral("输入序列号已耗尽，请建立新的认证会话。"));
        return false;
    }
    message.sequence = sequence;
    const auto wire = AgentInputProtocol::encode(message);
    const bool sent = replaceable ? m_link.sendLatestControl(*wire) : m_link.sendControl(*wire);
    if (!sent) {
        emitDiagnostic(QStringLiteral("输入控制数据发送失败。"));
        return false;
    }
    return true;
}

bool AgentInputChannel::connected() const {
    return m_link.state && m_link.state() == AgentTransport::State::Connected;
}

std::uint64_t AgentInputChannel::allocateSequence() {
    if (m_nextSequence == 0 || m_nextSequence == std::numeric_limits<std::uint64_t>::max())
        return 0;
    return m_nextSequence++;
}

void AgentInputChannel::handleTransportState(const std::uint64_t generation,
                                             const AgentTransport::State state) {
    if (state == AgentTransport::State::Disconnected || state == AgentTransport::State::Failed ||
        state == AgentTransport::State::Closed)
        terminateAttachment(generation, false);
}

void AgentInputChannel::handleTransportDestroyed(const std::uint64_t generation) {
    terminateAttachment(generation, false);
}

void AgentInputChannel::terminateAttachment(const std::uint64_t generation, const bool deliberate) {
    if (!m_attached || generation != m_generation)
        return;
    if (deliberate && m_role == AgentInputChannelRole::Controller && connected())
        static_cast<void>(sendReleaseAll());
    if (m_role == AgentInputChannelRole::Controlled)
        releasePressedInputOnce();
    resetAttachmentState();
}

void AgentInputChannel::resetAttachmentState() {
    QObject::disconnect(m_controlConnection);
    QObject::disconnect(m_stateConnection);
    QObject::disconnect(m_destroyedConnection);
    m_controlConnection = {};
    m_stateConnection = {};
    m_destroyedConnection = {};
    m_transport = nullptr;
    m_link = {};
    m_receiver.reset();
    m_nextSequence = 1;
    m_attached = false;
    ++m_generation;
}

void AgentInputChannel::releasePressedInputOnce() {
    if (m_releaseAttempted || !m_injector || !m_injector->hasPressedInput())
        return;
    m_releaseAttempted = true;
    const auto released = m_injector->releaseAll();
    if (!released.accepted)
        emitDiagnostic(released.error.isEmpty() ? QStringLiteral("原生输入释放失败。")
                                                : released.error);
}

void AgentInputChannel::emitDiagnostic(const QString &reason) {
    emit diagnostic(reason);
}

std::uint64_t AgentInputChannel::steadyMilliseconds() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

} // namespace remote::agent
