#pragma once

#include "AgentMediaCodec.h"
#include "AgentScreenCapture.h"
#include "AgentVideoProtocol.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <cstdint>
#include <memory>

namespace remote::agent {

class AgentTransport;
class AgentRtpVideoTransport;

using AgentDesktopStreamCodec = AgentMediaCodec;

// A GUI-thread capture source with a bounded background JPEG worker. This
// class owns no transport and can be attached to a later transport session.
class AgentDesktopStream final : public QObject {
    Q_OBJECT

  public:
    struct Settings {
        int framesPerSecond = 60;
        int jpegQuality = 75;
        int screenIndex = 0;
    };

    struct AdaptiveSettings {
        int framesPerSecond = 60;
        int jpegQuality = 75;
        int scalePercent = 100;
    };

    enum class VideoRoute { Unknown, Rtp, DataChannel };

    // Fixed-size, cumulative/local-stage observations. Durations are measured
    // only with this process's steady clock, so they remain meaningful even
    // when the two peers' clocks are unrelated.
    struct Telemetry {
        VideoRoute route = VideoRoute::Unknown;
        std::uint64_t capturedFrames = 0;
        std::uint64_t encodedFrames = 0;
        std::uint64_t receivedFrames = 0;
        std::uint64_t decodedFrames = 0;
        std::uint64_t droppedBeforeEncode = 0;
        std::uint64_t droppedBeforeDecode = 0;
        std::uint64_t droppedBeforePresentation = 0;
        std::uint64_t rejectedSendFrames = 0;
        std::uint64_t encodedFrameBytes = 0;
        std::uint64_t captureDurationMicros = 0;
        std::uint64_t encodeQueueMicros = 0;
        std::uint64_t encodeDurationMicros = 0;
        std::uint64_t decodeQueueMicros = 0;
        std::uint64_t decodeDurationMicros = 0;
        std::uint64_t presentationQueueMicros = 0;
    };

    explicit AgentDesktopStream(std::shared_ptr<const AgentScreenCapture> capture = {},
                                std::shared_ptr<const AgentDesktopStreamCodec> codec = {},
                                QObject *parent = nullptr);
    ~AgentDesktopStream() override;

    AgentDesktopStream(const AgentDesktopStream &) = delete;
    AgentDesktopStream &operator=(const AgentDesktopStream &) = delete;

    [[nodiscard]] bool setSettings(Settings settings);
    [[nodiscard]] Settings settings() const noexcept {
        return m_settings;
    }
    // Pure policy seam: pressure is clamped to [0, 3], where zero preserves
    // the configured settings.  The sender uses this with hysteresis.
    [[nodiscard]] static AdaptiveSettings adaptiveSettingsFor(const Settings &settings,
                                                              int pressure) noexcept;
    [[nodiscard]] AdaptiveSettings effectiveSettings() const noexcept {
        return m_effective;
    }
    [[nodiscard]] Telemetry telemetry() const noexcept;
    [[nodiscard]] bool startSender(AgentTransport *transport);
    [[nodiscard]] bool startReceiver(AgentTransport *transport);
    void stop();

    [[nodiscard]] AgentMediaCodecStatus codecStatus() const;
    [[nodiscard]] bool isSending() const noexcept {
        return m_sending;
    }
    [[nodiscard]] bool isReceiving() const noexcept {
        return m_receiving;
    }

  signals:
    void frameReceived(const QImage &image, std::uint64_t frameId,
                       std::uint64_t captureTimestampMicros);
    void diagnostic(const QString &message);
    void desktopStateChanged(const QString &state);

  private:
    struct Impl;

    void captureNextFrame();
    void ingestVideoPayload(const QByteArray &payload);
    void ingestRtpH264AccessUnit(const QByteArray &accessUnit, std::uint32_t rtpTimestamp);
    void encodedReady(AgentVideoFrame frame, std::uint64_t generation);
    void decodedReady(QImage image, AgentVideoFrame frame, std::uint64_t generation,
                      std::uint64_t decodeFinishedMicros);
    void reportDiagnostic(QString message, std::uint64_t generation);
    void attachDestroyedSignal(AgentTransport *transport);
    void scheduleNextCapture();

    std::shared_ptr<const AgentScreenCapture> m_capture;
    std::shared_ptr<Impl> m_impl;
    QTimer m_captureTimer;
    QPointer<AgentTransport> m_transport;
    QMetaObject::Connection m_videoConnection;
    QMetaObject::Connection m_rtpVideoConnection;
    QMetaObject::Connection m_rtpTrackConnection;
    QMetaObject::Connection m_keyFrameConnection;
    QMetaObject::Connection m_destroyedConnection;
    QMetaObject::Connection m_stateConnection;
    AgentVideoFragmenter m_fragmenter;
    AgentVideoReassembler m_reassembler;
    std::unique_ptr<AgentRtpVideoTransport> m_rtpVideo;
    Settings m_settings;
    AdaptiveSettings m_effective;
    std::uint64_t m_generation = 1;
    std::uint64_t m_nextFrameId = 0;
    std::uint64_t m_lastCongestionDrops = 0;
    int m_pressure = 0;
    int m_overloadedSamples = 0;
    int m_healthySamples = 0;
    int m_captureCadenceRemainder = 0;
    std::uint32_t m_rtpWidth = 0;
    std::uint32_t m_rtpHeight = 0;
    bool m_sending = false;
    bool m_receiving = false;
    bool m_receivingRtp = false;
    QString m_lastDiagnostic;
    QString m_lastDesktopState;
};

} // namespace remote::agent
