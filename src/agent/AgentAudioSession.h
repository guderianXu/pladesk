#pragma once

#include "agent/AgentAudioCodec.h"
#include "agent/AgentAudioDevice.h"
#include "agent/AgentAudioJitterBuffer.h"
#include "AgentPacketCodec.h"

#include <QMetaObject>
#include <QObject>
#include <QPointer>

#include <cstdint>

namespace remote::agent {

class AgentTransport;

class AgentAudioSession final : public QObject {
    Q_OBJECT

  public:
    explicit AgentAudioSession(QObject *parent = nullptr);
    ~AgentAudioSession() override;

    bool start(AgentTransport *transport, AgentPeerRole role);
    void stop();
    [[nodiscard]] bool active() const noexcept;

  signals:
    void diagnostic(const QString &message);

  private:
    void handlePcm(const QByteArray &pcm);
    void handleEncoded(const QByteArray &packet);
    void drainJitter();

    AgentAudioCodec m_codec;
    AgentAudioCaptureDevice m_capture;
    AgentAudioPlaybackDevice m_playback;
    AgentAudioJitterBuffer m_jitter;
    QPointer<AgentTransport> m_transport;
    QMetaObject::Connection m_audioConnection;
    QMetaObject::Connection m_stateConnection;
    QMetaObject::Connection m_captureConnection;
    AgentPeerRole m_role = AgentPeerRole::Controller;
    std::uint32_t m_sequence = 0;
    std::uint32_t m_timestamp = 0;
};

} // namespace remote::agent
