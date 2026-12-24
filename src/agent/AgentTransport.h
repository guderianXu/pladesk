#pragma once

#include "AgentPacketCodec.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace rtc {
class Track;
}

namespace remote::agent {

class AgentRtpVideoTransport;

struct AgentIceServer {
    QStringList urls;
    QString username;
    QString credential;
};

class AgentTransport final : public QObject {
    Q_OBJECT

  public:
    enum class State { Idle, Gathering, Connecting, Connected, Disconnected, Failed, Closed };
    Q_ENUM(State)

    // This is deliberately a transport observation, not a packet-loss estimate:
    // SCTP does not expose per-video-packet loss through this API.  The two drop
    // counters below count only frames deliberately discarded before SCTP.
    enum class PathType { P2P, TurnUdp, TurnTcp, Unknown };
    Q_ENUM(PathType)

    struct Telemetry {
        PathType pathType = PathType::Unknown;
        std::int64_t rttMs = -1;
        std::uint64_t sendBitrateBitsPerSecond = 0;
        std::size_t videoBufferedBytes = 0;
        std::uint64_t droppedStaleFrames = 0;
        std::uint64_t droppedCongestionFrames = 0;
    };

    explicit AgentTransport(AgentPeerRole localRole, QObject *parent = nullptr);
    ~AgentTransport() override;

    AgentTransport(const AgentTransport &) = delete;
    AgentTransport &operator=(const AgentTransport &) = delete;

    [[nodiscard]] static bool available() noexcept;
    // True only when the linked libdatachannel export was verified with media
    // handlers and SRTP symbols, not merely when its headers are present.
    [[nodiscard]] static constexpr bool mediaAvailable() noexcept {
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
        return true;
#else
        return false;
#endif
    }
    // Fixed video-channel policy used when the controller creates the SCTP
    // channel.  Exposed so callers and tests do not infer it from SDP (DCEP
    // reliability is negotiated in-band rather than represented by SDP).
    [[nodiscard]] static constexpr bool videoChannelUnordered() noexcept {
        return true;
    }
    [[nodiscard]] static constexpr unsigned int videoMaxRetransmits() noexcept {
        return 0;
    }
    [[nodiscard]] static constexpr bool gamepadChannelUnordered() noexcept {
        return true;
    }
    [[nodiscard]] static constexpr unsigned int gamepadMaxRetransmits() noexcept {
        return 0;
    }
    [[nodiscard]] static constexpr bool audioChannelUnordered() noexcept {
        return true;
    }
    [[nodiscard]] static constexpr unsigned int audioMaxRetransmits() noexcept {
        return 0;
    }
    [[nodiscard]] AgentPeerRole localRole() const noexcept {
        return m_localRole;
    }
    [[nodiscard]] State state() const noexcept;
    [[nodiscard]] Telemetry telemetry() const;
    // The negotiated H.264 track. Controlled owns its send-only track;
    // Controller exposes the remote receive-only track after the answer.
    // It remains null in DataChannel-only builds.
    [[nodiscard]] std::shared_ptr<rtc::Track> h264Track() const;
    // Narrow send-path proof used by AgentRtpVideoTransport: sendFrame() is
    // considered RTP only after the configured packetizer emitted an RTP
    // packet into its handler chain.
    [[nodiscard]] std::uint64_t h264OutboundRtpPackets() const noexcept;
    bool setSessionKey(QByteArray mediaKey);

    // The controller creates an offer immediately. The controlled peer waits
    // for setRemoteDescription("offer", ...) and then creates its answer.
    bool start(const std::vector<AgentIceServer> &iceServers = {});
    bool setRemoteDescription(QString type, QString sdp);
    bool addRemoteCandidate(QString candidate, QString mid);
    bool sendControl(QByteArray payload);
    // Replaceable real-time control retains only the newest unsent message
    // after the last discrete command. Pointer motion uses this path so a
    // click never waits behind a long FIFO of obsolete coordinates.
    bool sendLatestControl(QByteArray payload);
    // Queues a complete logical video frame. Under congestion a newer batch
    // replaces only the unsent remainder of the previous batch, never an
    // arbitrary individual fragment.
    bool sendVideoBatch(const std::vector<QByteArray> &payloads);
    bool sendVideo(QByteArray payload);
    // Gamepad state is replaceable per slot. A delayed old position is worse
    // than loss, so this path is unordered and never retransmitted.
    bool sendGamepad(std::uint8_t slot, QByteArray payload);
    // Reliable ordered bulk channel. Each payload remains independently
    // authenticated and callers must fragment logical transfers below the
    // AgentPacketCodec limit.
    bool sendClipboardBatch(const std::vector<QByteArray> &payloads);
    // Reliable ordered file-control/data lane. The queue is intentionally
    // small so the file controller streams from disk under SCTP backpressure.
    bool sendFileMessage(QByteArray payload);
    // Low-latency encoded audio. Stale queued packets are discarded instead
    // of retransmitted; the receiver's jitter buffer handles bounded gaps.
    bool sendAudio(QByteArray payload);
    void close();

  signals:
    void stateChanged(remote::agent::AgentTransport::State state);
    void localDescription(const QString &type, const QString &sdp);
    void localCandidate(const QString &candidate, const QString &mid);
    void controlMessage(const QByteArray &payload);
    void videoMessage(const QByteArray &payload);
    void gamepadMessage(const QByteArray &payload);
    void clipboardMessage(const QByteArray &payload);
    void fileMessage(const QByteArray &payload);
    void audioMessage(const QByteArray &payload);
    // Annex-B H.264 access units emitted by the verified RTP/SRTP receive
    // chain. The timestamp is the sender's 90 kHz RTP clock value.
    void h264AccessUnit(const QByteArray &accessUnit, std::uint32_t rtpTimestamp);
    // PLI/FIR is deliberately surfaced instead of silently pretending a
    // keyframe was produced; the codec keeps its bounded 30-frame IDR cadence.
    void keyFrameRequested();
    // Emitted only on the controlled peer after the outbound H.264 handler
    // has a bounded RTCP NACK responder in its chain.
    void h264NackResponderAvailable();
    void h264SrtpPacketReceived();
    void h264RtpPacketReceived();
    void h264TrackAvailable();
    void errorOccurred(const QString &message);

  private:
    friend class AgentRtpVideoTransport;
    struct Impl;
    void setState(State state);
    bool sendControlImpl(QByteArray payload, bool replaceable);
    bool sendH264RtpFrame(QByteArray accessUnit, std::uint32_t rtpTimestamp);

    AgentPeerRole m_localRole;
    State m_state = State::Idle;
    std::shared_ptr<Impl> m_impl;
};

} // namespace remote::agent

Q_DECLARE_METATYPE(remote::agent::AgentTransport::State)
