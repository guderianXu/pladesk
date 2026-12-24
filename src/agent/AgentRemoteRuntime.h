#pragma once

#include "AgentDesktopStream.h"
#include "AgentInputChannel.h"
#include "AgentMediaCodec.h"
#include "AgentSessionController.h"
#include "AgentSessionProtocol.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <cstdint>
#include <functional>
#include <memory>

namespace remote::agent {

// The runtime owns the lifecycle boundary between an authenticated session and
// the media/input workers.  Tests can provide this narrow seam without a real
// WebRTC transport, screen capture, or native input backend.
class AgentRemoteRuntimeComponents {
  public:
    using FrameCallback = std::function<void(QImage image, std::uint64_t frameId,
                                             std::uint64_t captureTimestampMicros)>;
    using DiagnosticCallback = std::function<void(QString message)>;
    using DesktopStateCallback = std::function<void(QString state)>;
    using LifecycleCallback = std::function<void()>;
    using DisplayModeCallback =
        std::function<void(bool ready, AgentSessionMode mode, QString error)>;

    virtual ~AgentRemoteRuntimeComponents() = default;
    AgentRemoteRuntimeComponents(const AgentRemoteRuntimeComponents &) = delete;
    AgentRemoteRuntimeComponents &operator=(const AgentRemoteRuntimeComponents &) = delete;

    AgentRemoteRuntimeComponents() = default;

    virtual bool start(AgentTransport *transport, AgentPeerRole role) = 0;
    virtual void stop() = 0;
    [[nodiscard]] virtual bool isSending() const noexcept = 0;
    [[nodiscard]] virtual bool isReceiving() const noexcept = 0;
    [[nodiscard]] virtual AgentMediaCodecStatus codecStatus() const = 0;
    // These two snapshots are intentionally a narrow read-only seam.  The
    // production component reads the live transport/stream; tests can provide
    // deterministic observations without constructing media workers.
    [[nodiscard]] virtual AgentTransport::Telemetry telemetry() const {
        return {};
    }
    [[nodiscard]] virtual AgentDesktopStream::AdaptiveSettings effectiveSettings() const {
        return {};
    }
    [[nodiscard]] virtual AgentDesktopStream::Telemetry streamTelemetry() const {
        return {};
    }
    [[nodiscard]] virtual bool nativeGamepadAvailable() const {
        return false;
    }
    [[nodiscard]] virtual QString nativeGamepadBackend() const {
        return {};
    }
    [[nodiscard]] virtual bool virtualDisplayAvailable() const noexcept {
        return false;
    }
    virtual bool setDisplayMode(AgentSessionMode mode, QString *error) {
        if (mode == AgentSessionMode::PhysicalMirror)
            return true;
        if (error)
            *error = QStringLiteral("virtual-display-unavailable");
        return false;
    }
    virtual bool setDisplayConfiguration(const AgentSessionConfigure &configuration,
                                         QString *error) {
        return setDisplayMode(configuration.mode, error);
    }
    [[nodiscard]] virtual AgentSessionMode displayMode() const noexcept {
        return AgentSessionMode::PhysicalMirror;
    }
    [[nodiscard]] virtual bool displayModeReady() const noexcept {
        return true;
    }
    [[nodiscard]] virtual QSize desktopSize() const {
        return {};
    }
    [[nodiscard]] virtual QString captureBackend() const {
        return QStringLiteral("qt-desktop-capture");
    }

    virtual bool sendPointerMove(std::uint16_t x, std::uint16_t y) = 0;
    virtual bool sendPointerButton(AgentPointerButton button, AgentButtonAction action,
                                   std::uint8_t buttons, std::uint16_t x, std::uint16_t y) = 0;
    virtual bool sendWheel(std::int16_t horizontal, std::int16_t vertical, std::uint16_t x,
                           std::uint16_t y) = 0;
    virtual bool sendKey(std::uint16_t usbHidUsage, std::uint16_t modifiers,
                         AgentKeyAction action) = 0;
    virtual bool sendText(QByteArray utf8) = 0;
    virtual bool sendReleaseAll() = 0;

    virtual void setCallbacks(FrameCallback frame, DiagnosticCallback diagnostic,
                              DesktopStateCallback desktopState, LifecycleCallback lifecycle,
                              DisplayModeCallback displayMode) = 0;
};

class AgentRemoteRuntime final : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    Q_PROPERTY(bool sending READ sending NOTIFY sendingChanged)
    Q_PROPERTY(bool receiving READ receiving NOTIFY receivingChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(int frameWidth READ frameWidth NOTIFY frameMetadataChanged)
    Q_PROPERTY(int frameHeight READ frameHeight NOTIFY frameMetadataChanged)
    Q_PROPERTY(QString codecLabel READ codecLabel NOTIFY codecChanged)
    Q_PROPERTY(bool hardwareCodec READ hardwareCodec NOTIFY codecChanged)
    Q_PROPERTY(QString pathLabel READ pathLabel NOTIFY telemetryChanged)
    Q_PROPERTY(qint64 rttMs READ rttMs NOTIFY telemetryChanged)
    Q_PROPERTY(qint64 decodeLatencyMs READ decodeLatencyMs NOTIFY telemetryChanged)
    Q_PROPERTY(qint64 estimatedLatencyMs READ estimatedLatencyMs NOTIFY telemetryChanged)
    Q_PROPERTY(qint64 captureLatencyMs READ captureLatencyMs NOTIFY telemetryChanged)
    Q_PROPERTY(qint64 encodeLatencyMs READ encodeLatencyMs NOTIFY telemetryChanged)
    Q_PROPERTY(qint64 presentationLatencyMs READ presentationLatencyMs NOTIFY telemetryChanged)
    Q_PROPERTY(int actualVideoFps READ actualVideoFps NOTIFY telemetryChanged)
    Q_PROPERTY(QString videoRouteLabel READ videoRouteLabel NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong sendBitrate READ sendBitrate NOTIFY telemetryChanged)
    Q_PROPERTY(
        qulonglong sendBitrateBitsPerSecond READ sendBitrateBitsPerSecond NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong videoBuffered READ videoBuffered NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong videoBufferedBytes READ videoBufferedBytes NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong droppedVideo READ droppedVideo NOTIFY telemetryChanged)
    Q_PROPERTY(qulonglong droppedVideoFrames READ droppedVideoFrames NOTIFY telemetryChanged)
    Q_PROPERTY(int adaptiveFps READ adaptiveFps NOTIFY telemetryChanged)
    Q_PROPERTY(int adaptiveFramesPerSecond READ adaptiveFramesPerSecond NOTIFY telemetryChanged)
    Q_PROPERTY(int adaptiveQuality READ adaptiveQuality NOTIFY telemetryChanged)
    Q_PROPERTY(int adaptiveJpegQuality READ adaptiveJpegQuality NOTIFY telemetryChanged)
    Q_PROPERTY(int adaptiveScale READ adaptiveScale NOTIFY telemetryChanged)
    Q_PROPERTY(int adaptiveScalePercent READ adaptiveScalePercent NOTIFY telemetryChanged)
    Q_PROPERTY(bool sessionStateConfirmed READ sessionStateConfirmed NOTIFY sessionStateChanged)
    Q_PROPERTY(QString sessionConfigurationStatus READ sessionConfigurationStatus NOTIFY
                   sessionStateChanged)
    Q_PROPERTY(QString sessionErrorCode READ sessionErrorCode NOTIFY sessionStateChanged)
    Q_PROPERTY(QString actualDisplayMode READ actualDisplayMode NOTIFY sessionStateChanged)
    Q_PROPERTY(int actualDesktopWidth READ actualDesktopWidth NOTIFY sessionStateChanged)
    Q_PROPERTY(int actualDesktopHeight READ actualDesktopHeight NOTIFY sessionStateChanged)
    Q_PROPERTY(QString actualDesktopState READ actualDesktopState NOTIFY sessionStateChanged)
    Q_PROPERTY(int actualStreamWidth READ actualStreamWidth NOTIFY sessionStateChanged)
    Q_PROPERTY(int actualStreamHeight READ actualStreamHeight NOTIFY sessionStateChanged)
    Q_PROPERTY(
        bool virtualDisplayAvailable READ virtualDisplayAvailable NOTIFY hostCapabilitiesChanged)
    Q_PROPERTY(
        bool secureDesktopAvailable READ secureDesktopAvailable NOTIFY hostCapabilitiesChanged)
    Q_PROPERTY(
        bool nativeGamepadAvailable READ nativeGamepadAvailable NOTIFY hostCapabilitiesChanged)
    Q_PROPERTY(
        QString nativeGamepadBackend READ nativeGamepadBackend NOTIFY hostCapabilitiesChanged)
    Q_PROPERTY(QString diagnostic READ diagnostic NOTIFY diagnosticChanged)

  public:
    explicit AgentRemoteRuntime(AgentSessionController *controller, QObject *parent = nullptr);
    explicit AgentRemoteRuntime(AgentSessionController *controller,
                                std::unique_ptr<AgentRemoteRuntimeComponents> components,
                                QObject *parent = nullptr);
    ~AgentRemoteRuntime() override;

    AgentRemoteRuntime(const AgentRemoteRuntime &) = delete;
    AgentRemoteRuntime &operator=(const AgentRemoteRuntime &) = delete;

    [[nodiscard]] bool ready() const noexcept {
        return m_ready;
    }
    [[nodiscard]] bool sending() const noexcept {
        return m_sending;
    }
    [[nodiscard]] bool receiving() const noexcept {
        return m_receiving;
    }
    [[nodiscard]] bool hasFrame() const noexcept {
        return m_hasFrame;
    }
    [[nodiscard]] int frameWidth() const noexcept {
        return m_frameWidth;
    }
    [[nodiscard]] int frameHeight() const noexcept {
        return m_frameHeight;
    }
    [[nodiscard]] QString codecLabel() const {
        return m_codecLabel;
    }
    [[nodiscard]] bool hardwareCodec() const noexcept {
        return m_hardwareCodec;
    }
    [[nodiscard]] QString pathLabel() const {
        return m_pathLabel;
    }
    [[nodiscard]] qint64 rttMs() const noexcept {
        return m_rttMs;
    }
    [[nodiscard]] qint64 decodeLatencyMs() const noexcept {
        return m_decodeLatencyMs;
    }
    [[nodiscard]] qint64 estimatedLatencyMs() const noexcept {
        return m_estimatedLatencyMs;
    }
    [[nodiscard]] qint64 captureLatencyMs() const noexcept {
        return m_captureLatencyMs;
    }
    [[nodiscard]] qint64 encodeLatencyMs() const noexcept {
        return m_encodeLatencyMs;
    }
    [[nodiscard]] qint64 presentationLatencyMs() const noexcept {
        return m_presentationLatencyMs;
    }
    [[nodiscard]] int actualVideoFps() const noexcept {
        return m_actualVideoFps;
    }
    [[nodiscard]] QString videoRouteLabel() const {
        return m_videoRouteLabel;
    }
    [[nodiscard]] qulonglong sendBitrate() const noexcept {
        return m_sendBitrateBitsPerSecond;
    }
    [[nodiscard]] qulonglong sendBitrateBitsPerSecond() const noexcept {
        return m_sendBitrateBitsPerSecond;
    }
    [[nodiscard]] qulonglong videoBuffered() const noexcept {
        return m_videoBufferedBytes;
    }
    [[nodiscard]] qulonglong videoBufferedBytes() const noexcept {
        return m_videoBufferedBytes;
    }
    [[nodiscard]] qulonglong droppedVideo() const noexcept {
        return m_droppedVideoFrames;
    }
    [[nodiscard]] qulonglong droppedVideoFrames() const noexcept {
        return m_droppedVideoFrames;
    }
    [[nodiscard]] int adaptiveFps() const noexcept {
        return m_adaptiveFramesPerSecond;
    }
    [[nodiscard]] int adaptiveFramesPerSecond() const noexcept {
        return m_adaptiveFramesPerSecond;
    }
    [[nodiscard]] int adaptiveQuality() const noexcept {
        return m_adaptiveJpegQuality;
    }
    [[nodiscard]] int adaptiveJpegQuality() const noexcept {
        return m_adaptiveJpegQuality;
    }
    [[nodiscard]] int adaptiveScale() const noexcept {
        return m_adaptiveScalePercent;
    }
    [[nodiscard]] int adaptiveScalePercent() const noexcept {
        return m_adaptiveScalePercent;
    }
    [[nodiscard]] bool sessionStateConfirmed() const noexcept {
        return m_sessionStateConfirmed;
    }
    [[nodiscard]] QString sessionConfigurationStatus() const {
        return m_sessionConfigurationStatus;
    }
    [[nodiscard]] QString sessionErrorCode() const {
        return m_sessionErrorCode;
    }
    [[nodiscard]] QString actualDisplayMode() const {
        return m_actualDisplayMode;
    }
    [[nodiscard]] int actualDesktopWidth() const noexcept {
        return m_actualDesktopWidth;
    }
    [[nodiscard]] int actualDesktopHeight() const noexcept {
        return m_actualDesktopHeight;
    }
    [[nodiscard]] QString actualDesktopState() const {
        return m_actualDesktopState;
    }
    [[nodiscard]] int actualStreamWidth() const noexcept {
        return m_actualStreamWidth;
    }
    [[nodiscard]] int actualStreamHeight() const noexcept {
        return m_actualStreamHeight;
    }
    [[nodiscard]] bool virtualDisplayAvailable() const noexcept {
        return m_virtualDisplayAvailable;
    }
    [[nodiscard]] bool secureDesktopAvailable() const noexcept {
        return m_secureDesktopAvailable;
    }
    [[nodiscard]] bool nativeGamepadAvailable() const noexcept {
        return m_nativeGamepadAvailable;
    }
    [[nodiscard]] QString nativeGamepadBackend() const {
        return m_nativeGamepadBackend;
    }
    [[nodiscard]] static AgentHostCapabilities localHostCapabilities();
    // Pure capability decision shared by runtime ingress and regression tests.
    // An empty error means the mode is genuinely applicable on this host.
    [[nodiscard]] static QString sessionConfigurationError(AgentSessionMode mode);
    [[nodiscard]] QString diagnostic() const {
        return m_diagnostic;
    }

    // C++ handoff entry point. Production uses the authenticated signal from
    // AgentSessionController; tests can invoke the same boundary directly.
    bool handoff(AgentTransport *transport, AgentPeerRole role, std::uint64_t generation);

    Q_INVOKABLE bool sendPointerMove(int x, int y);
    Q_INVOKABLE bool sendPointerButton(int button, int action, int buttons, int x, int y);
    Q_INVOKABLE bool sendWheel(int horizontal, int vertical, int x, int y);
    Q_INVOKABLE bool sendUsbHidKey(int usage, int modifiers, int action);
    Q_INVOKABLE bool sendText(const QString &text);
    Q_INVOKABLE bool sendReleaseAll();
    // The Controller never treats this request as applied locally.  Only a
    // SessionState from the Controlled peer confirms the actual state.
    Q_INVOKABLE bool requestSessionConfiguration(const QString &mode, int width, int height,
                                                 int dpiScale, int maxFps);
    [[nodiscard]] Q_INVOKABLE QString diagnosticSummary() const;
    Q_INVOKABLE bool exportDiagnosticSummary(const QUrl &destination);

  signals:
    void readyChanged();
    void sendingChanged();
    void receivingChanged();
    void hasFrameChanged();
    void frameMetadataChanged();
    void codecChanged();
    void telemetryChanged();
    void diagnosticChanged();
    void sessionStateChanged();
    void hostCapabilitiesChanged();
    void frameReady(const QImage &image);

  private slots:
    void authenticatedTransportHandoff(remote::agent::AgentTransport *transport,
                                       remote::agent::AgentPeerRole role, quint64 generation);
    void controllerStateChanged();
    void firstFrameTimedOut();
    void refreshTelemetry();

  private:
    void stopRuntime(QString reason = {});
    void handleFrame(std::uint64_t epoch, QImage image, std::uint64_t frameId,
                     std::uint64_t captureTimestampMicros);
    void handleDiagnostic(std::uint64_t epoch, QString message);
    void handleDesktopState(std::uint64_t epoch, QString state);
    void handleDisplayModeState(std::uint64_t epoch, bool ready, AgentSessionMode mode,
                                QString error);
    void handleLifecycle(std::uint64_t epoch);
    void updateCodecStatus(const AgentMediaCodecStatus &status);
    void resetTelemetry();
    void resetSessionProtocolState();
    void processSessionControl(std::uint64_t epoch, const QByteArray &payload);
    void applySessionState(const AgentSessionState &state);
    void applyRemoteVideoTelemetry(const AgentVideoTelemetryReport &report);
    void sendControlledVideoTelemetry(const AgentDesktopStream::Telemetry &stream,
                                      const AgentTransport::Telemetry &transport, int sourceFps);
    void sendControlledCapabilities();
    void sendControlledState(const AgentSessionConfigure &request, bool accepted,
                             QString errorCode = {});
    [[nodiscard]] static std::optional<AgentSessionMode> sessionModeFromName(const QString &mode);
    [[nodiscard]] static QString sessionModeName(AgentSessionMode mode);
    [[nodiscard]] QString activeCodecToken() const;
    void setDiagnostic(QString message);
    [[nodiscard]] bool inputReady();
    [[nodiscard]] bool rejectInput();
    [[nodiscard]] static QString sanitizeDiagnostic(QString message);

    AgentSessionController *m_controller = nullptr;
    std::unique_ptr<AgentRemoteRuntimeComponents> m_components;
    std::uint64_t m_epoch = 0;
    std::uint64_t m_generation = 0;
    AgentPeerRole m_role = AgentPeerRole::Controller;
    bool m_hasRole = false;
    bool m_ready = false;
    bool m_sending = false;
    bool m_receiving = false;
    bool m_hasFrame = false;
    int m_frameWidth = 0;
    int m_frameHeight = 0;
    QString m_codecLabel = QStringLiteral("JPEG 回退");
    bool m_hardwareCodec = false;
    QString m_pathLabel = QStringLiteral("检测中");
    qint64 m_rttMs = -1;
    qint64 m_decodeLatencyMs = -1;
    qint64 m_estimatedLatencyMs = -1;
    qint64 m_captureLatencyMs = -1;
    qint64 m_encodeLatencyMs = -1;
    qint64 m_presentationLatencyMs = -1;
    int m_actualVideoFps = 0;
    QString m_videoRouteLabel = QStringLiteral("检测中");
    qulonglong m_sendBitrateBitsPerSecond = 0;
    qulonglong m_videoBufferedBytes = 0;
    qulonglong m_droppedVideoFrames = 0;
    int m_adaptiveFramesPerSecond = 0;
    int m_adaptiveJpegQuality = 0;
    int m_adaptiveScalePercent = 0;
    AgentVideoTelemetryReport m_remoteVideoTelemetry;
    bool m_hasRemoteVideoTelemetry = false;
    std::uint64_t m_lastVideoFrameCount = 0;
    std::uint64_t m_lastVideoSampleMicros = 0;
    QString m_diagnostic;
    QTimer m_firstFrameTimer;
    QTimer m_telemetryTimer;
    QPointer<AgentTransport> m_sessionTransport;
    QMetaObject::Connection m_sessionControlConnection;
    bool m_sessionStateConfirmed = false;
    QString m_sessionConfigurationStatus = QStringLiteral("waiting");
    QString m_sessionErrorCode;
    QString m_actualDisplayMode;
    int m_actualDesktopWidth = 0;
    int m_actualDesktopHeight = 0;
    QString m_actualDesktopState;
    int m_actualStreamWidth = 0;
    int m_actualStreamHeight = 0;
    bool m_virtualDisplayAvailable = false;
    bool m_secureDesktopAvailable = false;
    bool m_nativeGamepadAvailable = false;
    QString m_nativeGamepadBackend;
    bool m_firstFrameTimedOut = false;
    int m_consecutiveBlackFrames = 0;
    bool m_blackFrameWarning = false;
    bool m_desktopStateWarning = false;
    QString m_controlledDesktopState = QStringLiteral("unknown");
    AgentSessionConfigure m_lastControlledRequest;
};

} // namespace remote::agent
