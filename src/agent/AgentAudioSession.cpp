#include "agent/AgentAudioSession.h"

#include "agent/AgentAudioProtocol.h"
#include "agent/AgentTransport.h"

namespace remote::agent {

AgentAudioSession::AgentAudioSession(QObject *parent)
    : QObject(parent), m_capture(this) {}

AgentAudioSession::~AgentAudioSession() { stop(); }

bool AgentAudioSession::start(AgentTransport *transport, const AgentPeerRole role) {
    stop();
    if (!transport || !m_codec.status().available)
        return false;
    m_transport = transport;
    m_role = role;
    m_sequence = 0;
    m_timestamp = 0;
    m_jitter.reset();
    m_audioConnection = connect(transport, &AgentTransport::audioMessage, this,
                                &AgentAudioSession::handleEncoded);
    m_stateConnection = connect(transport, &AgentTransport::stateChanged, this,
                                [this](const AgentTransport::State state) {
                                    if (state == AgentTransport::State::Disconnected ||
                                        state == AgentTransport::State::Failed ||
                                        state == AgentTransport::State::Closed)
                                        stop();
                                });
    if (role == AgentPeerRole::Controlled) {
        m_captureConnection = connect(&m_capture, &AgentAudioCaptureDevice::pcmReady, this,
                                      &AgentAudioSession::handlePcm);
        if (!AgentAudioCaptureDevice::supported() || !m_capture.start()) {
            emit diagnostic(m_capture.errorMessage().isEmpty()
                                ? QStringLiteral("当前被控平台暂不支持系统声音采集。")
                                : m_capture.errorMessage());
            stop();
            return false;
        }
    } else {
        if (!AgentAudioPlaybackDevice::supported() || !m_playback.start()) {
            emit diagnostic(m_playback.errorMessage().isEmpty()
                                ? QStringLiteral("当前控制平台暂不支持远端音频播放。")
                                : m_playback.errorMessage());
            stop();
            return false;
        }
    }
    emit diagnostic(role == AgentPeerRole::Controlled
                        ? QStringLiteral("远端系统声音传输已开启（Opus 48 kHz）。")
                        : QStringLiteral("远端系统声音播放已开启（Opus 48 kHz）。"));
    return true;
}

void AgentAudioSession::stop() {
    disconnect(m_audioConnection);
    disconnect(m_stateConnection);
    disconnect(m_captureConnection);
    m_audioConnection = {};
    m_stateConnection = {};
    m_captureConnection = {};
    m_capture.stop();
    m_playback.stop();
    m_jitter.reset();
    m_transport = nullptr;
}

bool AgentAudioSession::active() const noexcept {
    return m_role == AgentPeerRole::Controlled ? m_capture.active() : m_playback.active();
}

void AgentAudioSession::handlePcm(const QByteArray &pcm) {
    if (!m_transport || m_role != AgentPeerRole::Controlled)
        return;
    const auto encoded = m_codec.encodePcm(pcm, 2);
    if (!encoded)
        return;
    AgentAudioFrame frame;
    frame.channels = 2;
    frame.sampleCount = AgentAudioCodec::DefaultFrameSamples;
    frame.sequence = m_sequence++;
    frame.timestamp = m_timestamp;
    m_timestamp += frame.sampleCount;
    frame.payload = *encoded;
    const auto packet = AgentAudioProtocol::encode(frame);
    if (packet)
        static_cast<void>(m_transport->sendAudio(*packet));
}

void AgentAudioSession::handleEncoded(const QByteArray &packet) {
    if (m_role != AgentPeerRole::Controller || !m_playback.active())
        return;
    auto frame = AgentAudioProtocol::decode(packet);
    if (!frame)
        return;
    static_cast<void>(m_jitter.push(std::move(*frame)));
    drainJitter();
}

void AgentAudioSession::drainJitter() {
    for (;;) {
        auto output = m_jitter.take();
        if (output.result == AgentAudioJitterBuffer::Result::NotReady)
            return;
        if (output.result == AgentAudioJitterBuffer::Result::Gap) {
            static_cast<void>(m_playback.enqueue(QByteArray(
                AgentAudioCodec::DefaultFrameSamples * 2 * AgentAudioCodec::BytesPerSample,
                '\0')));
            continue;
        }
        const auto pcm = m_codec.decodeOpus(output.frame.payload, output.frame.channels,
                                            output.frame.sampleCount);
        if (pcm)
            static_cast<void>(m_playback.enqueue(*pcm));
    }
}

} // namespace remote::agent
