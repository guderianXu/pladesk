#pragma once

#include "AgentGamepadBackend.h"
#include "AgentTransport.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace remote::agent {

class AgentGamepadChannel final : public QObject {
    Q_OBJECT

  public:
    explicit AgentGamepadChannel(AgentPeerRole role, QObject *parent = nullptr);
    ~AgentGamepadChannel() override;

    void attachTransport(AgentTransport *transport);
    void detachTransport();
    [[nodiscard]] bool available() const;
    [[nodiscard]] QString backendName() const;
    [[nodiscard]] QString backendError() const;

  signals:
    void diagnostic(const QString &message);
    void availabilityChanged();

  private:
    void poll();
    void process(const QByteArray &wire);
    void sendState(const AgentGamepadState &state);
    void sendRelease(std::uint8_t slot);
    void releaseAll();
    [[nodiscard]] std::uint64_t allocateSequence(std::uint8_t slot);
    [[nodiscard]] static std::uint64_t steadyMilliseconds() noexcept;
    [[nodiscard]] static bool sameState(const AgentGamepadState &left,
                                        const AgentGamepadState &right) noexcept;

    AgentPeerRole m_role;
    QPointer<AgentTransport> m_transport;
    std::unique_ptr<AgentGamepadSource> m_source;
    std::unique_ptr<AgentGamepadSink> m_sink;
    QTimer m_pollTimer;
    QMetaObject::Connection m_messageConnection;
    QMetaObject::Connection m_stateConnection;
    QMetaObject::Connection m_destroyedConnection;
    AgentGamepadReceiver m_receiver;
    std::array<std::optional<AgentGamepadState>, 4> m_lastStates;
    std::array<std::uint64_t, 4> m_sequences{1, 1, 1, 1};
    std::array<std::uint64_t, 4> m_lastSentAt{};
    QString m_lastDiagnostic;
};

} // namespace remote::agent
