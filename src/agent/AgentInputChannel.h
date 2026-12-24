#pragma once

#include "AgentInputInjector.h"
#include "AgentInputProtocol.h"
#include "AgentTransport.h"

#include <QObject>
#include <QPointer>

#include <cstdint>
#include <functional>
#include <memory>

namespace remote::agent {

enum class AgentInputChannelRole : std::uint8_t { Controller, Controlled };

// A deliberately narrow link seam: production attaches AgentTransport directly, while
// deterministic tests can supply only the two transport operations this channel needs.
struct AgentInputChannelLink {
    std::function<AgentTransport::State()> state;
    std::function<bool(QByteArray)> sendControl;
    std::function<bool(QByteArray)> sendLatestControl;
};

class AgentInputChannel final : public QObject {
    Q_OBJECT

  public:
    explicit AgentInputChannel(AgentInputChannelRole role,
                               std::unique_ptr<AgentInputInjector> injector = {},
                               QObject *parent = nullptr);
    ~AgentInputChannel() override;

    AgentInputChannel(const AgentInputChannel &) = delete;
    AgentInputChannel &operator=(const AgentInputChannel &) = delete;

    [[nodiscard]] AgentInputChannelRole role() const noexcept {
        return m_role;
    }
    [[nodiscard]] bool isAttached() const noexcept;
    [[nodiscard]] std::uint64_t nextSequence() const noexcept {
        return m_nextSequence;
    }

    void attachTransport(AgentTransport *transport);
    void attachLink(AgentInputChannelLink link);
    void detachTransport();

    [[nodiscard]] bool sendPointerMove(std::uint16_t x, std::uint16_t y);
    [[nodiscard]] bool sendPointerButton(AgentPointerButton button, AgentButtonAction action,
                                         std::uint8_t buttons, std::uint16_t x, std::uint16_t y);
    [[nodiscard]] bool sendWheel(std::int16_t horizontal, std::int16_t vertical, std::uint16_t x,
                                 std::uint16_t y);
    [[nodiscard]] bool sendKey(std::uint16_t usbHidUsage, std::uint16_t modifiers,
                               AgentKeyAction action);
    [[nodiscard]] bool sendText(QByteArray utf8);
    [[nodiscard]] bool sendReleaseAll();

    // Authenticated control ingress seam. AgentTransport::controlMessage is connected here.
    void processControlMessage(const QByteArray &payload);

  signals:
    void diagnostic(const QString &reason);
    void messageRejected(remote::agent::AgentInputReceiveResult result);

  private:
    [[nodiscard]] bool sendMessage(AgentInputMessage message, bool replaceable = false);
    [[nodiscard]] bool connected() const;
    [[nodiscard]] std::uint64_t allocateSequence();
    void handleTransportState(std::uint64_t generation, AgentTransport::State state);
    void handleTransportDestroyed(std::uint64_t generation);
    void terminateAttachment(std::uint64_t generation, bool deliberate);
    void resetAttachmentState();
    void releasePressedInputOnce();
    void emitDiagnostic(const QString &reason);
    [[nodiscard]] static std::uint64_t steadyMilliseconds() noexcept;

    AgentInputChannelRole m_role;
    std::unique_ptr<AgentInputInjector> m_injector;
    QPointer<AgentTransport> m_transport;
    AgentInputChannelLink m_link;
    QMetaObject::Connection m_controlConnection;
    QMetaObject::Connection m_stateConnection;
    QMetaObject::Connection m_destroyedConnection;
    AgentInputReceiver m_receiver;
    std::uint64_t m_generation = 0;
    std::uint64_t m_nextSequence = 1;
    bool m_attached = false;
    bool m_releaseAttempted = false;
};

} // namespace remote::agent
