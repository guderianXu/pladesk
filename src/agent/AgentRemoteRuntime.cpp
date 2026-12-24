#include "agent/AgentRemoteRuntime.h"

#include "agent/AgentProductionComponents.h"
#include "agent/AgentTransport.h"

#include <QMetaObject>
#include <QCoreApplication>
#include <QDateTime>
#include <QSaveFile>
#include <QSysInfo>

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

namespace remote::agent {
namespace {

[[nodiscard]] std::uint64_t steadyMicros() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}


[[nodiscard]] bool inUnsigned16Range(const int value) noexcept {
    return value >= 0 && value <= std::numeric_limits<std::uint16_t>::max();
}

[[nodiscard]] bool validHidUsage(const int usage) noexcept {
    return (usage >= 0x04 && usage <= 0xa4) || (usage >= 0xb0 && usage <= 0xdd) ||
           (usage >= 0xe0 && usage <= 0xe7);
}

[[nodiscard]] bool validButtonMask(const int button, const int action, const int buttons) noexcept {
    if (button < 1 || button > 5 || (action != 0 && action != 1) || buttons < 0 || buttons > 0x1f)
        return false;
    const int bit = 1 << (button - 1);
    return action == 0 ? (buttons & bit) == 0 : (buttons & bit) != 0;
}

[[nodiscard]] bool validCommittedText(const QByteArray &utf8) {
    AgentInputMessage message;
    message.type = AgentInputType::Text;
    message.sequence = 1;
    message.text.utf8 = utf8;
    return AgentInputProtocol::encode(message).has_value();
}

[[nodiscard]] bool isNearlyBlackFrame(const QImage &image) noexcept {
    if (image.isNull() || image.format() != QImage::Format_RGBA8888)
        return false;
    const qsizetype pixelCount = static_cast<qsizetype>(image.width()) * image.height();
    if (pixelCount <= 0)
        return false;

    constexpr qsizetype sampleBudget = 4096;
    const qsizetype stride = std::max<qsizetype>(1, pixelCount / sampleBudget);
    qsizetype samples = 0;
    qsizetype blackSamples = 0;
    for (qsizetype index = 0; index < pixelCount; index += stride) {
        const int y = static_cast<int>(index / image.width());
        const int x = static_cast<int>(index % image.width());
        const auto *pixel = image.constScanLine(y) + x * 4;
        ++samples;
        if (pixel[0] <= 4 && pixel[1] <= 4 && pixel[2] <= 4)
            ++blackSamples;
    }
    return samples > 0 && blackSamples * 1000 >= samples * 995;
}

[[nodiscard]] QString pathLabelFor(const AgentTransport::PathType pathType) {
    switch (pathType) {
    case AgentTransport::PathType::P2P:
        return QStringLiteral("P2P");
    case AgentTransport::PathType::TurnUdp:
        return QStringLiteral("TURN UDP");
    case AgentTransport::PathType::TurnTcp:
        return QStringLiteral("TURN TCP");
    case AgentTransport::PathType::Unknown:
        return QStringLiteral("检测中");
    }
    return QStringLiteral("检测中");
}

[[nodiscard]] qulonglong saturatedDropCount(const AgentTransport::Telemetry &telemetry) noexcept {
    constexpr auto Maximum = std::numeric_limits<qulonglong>::max();
    const auto stale = static_cast<qulonglong>(telemetry.droppedStaleFrames);
    const auto congestion = static_cast<qulonglong>(telemetry.droppedCongestionFrames);
    return congestion > Maximum - stale ? Maximum : stale + congestion;
}

[[nodiscard]] qulonglong streamDropCount(
    const AgentDesktopStream::Telemetry &telemetry) noexcept {
    constexpr auto Maximum = std::numeric_limits<qulonglong>::max();
    qulonglong result = 0;
    for (const auto count : {telemetry.droppedBeforeEncode, telemetry.droppedBeforeDecode,
                             telemetry.droppedBeforePresentation,
                             telemetry.rejectedSendFrames}) {
        const auto value = static_cast<qulonglong>(count);
        result = value > Maximum - result ? Maximum : result + value;
    }
    return result;
}

[[nodiscard]] int boundedInt(const std::uint64_t value, const int maximum) noexcept {
    return static_cast<int>(std::min<std::uint64_t>(value, static_cast<std::uint64_t>(maximum)));
}

[[nodiscard]] qint64 millisecondsForMicros(const std::uint64_t micros) noexcept {
    return static_cast<qint64>((micros + 999U) / 1000U);
}

[[nodiscard]] QString videoRouteToken(const AgentDesktopStream::VideoRoute route) {
    switch (route) {
    case AgentDesktopStream::VideoRoute::Rtp: return QStringLiteral("rtp");
    case AgentDesktopStream::VideoRoute::DataChannel: return QStringLiteral("data-channel");
    case AgentDesktopStream::VideoRoute::Unknown: return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

[[nodiscard]] QString videoRouteLabelForToken(const QString &route) {
    if (route == QStringLiteral("rtp"))
        return QStringLiteral("RTP/SRTP");
    if (route == QStringLiteral("data-channel"))
        return QStringLiteral("DataChannel 回退");
    return QStringLiteral("检测中");
}

} // namespace

AgentRemoteRuntime::AgentRemoteRuntime(AgentSessionController *controller, QObject *parent)
    : AgentRemoteRuntime(controller, std::unique_ptr<AgentRemoteRuntimeComponents>{}, parent) {}

AgentRemoteRuntime::AgentRemoteRuntime(AgentSessionController *controller,
                                       std::unique_ptr<AgentRemoteRuntimeComponents> components,
                                       QObject *parent)
    : QObject(parent), m_controller(controller), m_components(std::move(components)) {
    if (!m_components)
        m_components = createAgentProductionComponents();
    m_firstFrameTimer.setSingleShot(true);
    m_firstFrameTimer.setInterval(5'000);
    connect(&m_firstFrameTimer, &QTimer::timeout, this, &AgentRemoteRuntime::firstFrameTimedOut);
    m_telemetryTimer.setInterval(500);
    connect(&m_telemetryTimer, &QTimer::timeout, this, &AgentRemoteRuntime::refreshTelemetry);
    if (!m_controller)
        return;

    // Use the meta-object boundary here deliberately: this keeps the runtime
    // linkable in lightweight tests without pulling in the account/backend
    // implementation, while production still receives the authenticated
    // C++-only signal and no secret-bearing object reaches QML.
    QObject::connect(m_controller,
                     SIGNAL(authenticatedTransportReady(remote::agent::AgentTransport *,
                                                        remote::agent::AgentPeerRole, quint64)),
                     this,
                     SLOT(authenticatedTransportHandoff(remote::agent::AgentTransport *,
                                                        remote::agent::AgentPeerRole, quint64)));
    QObject::connect(m_controller, SIGNAL(stateChanged()), this, SLOT(controllerStateChanged()));
}

AgentRemoteRuntime::~AgentRemoteRuntime() {
    stopRuntime();
}

QString AgentRemoteRuntime::diagnosticSummary() const {
    const QString desktopSize = m_actualDesktopWidth > 0 && m_actualDesktopHeight > 0
                                    ? QStringLiteral("%1x%2")
                                          .arg(m_actualDesktopWidth)
                                          .arg(m_actualDesktopHeight)
                                    : QStringLiteral("unknown");
    const QString streamSize = m_actualStreamWidth > 0 && m_actualStreamHeight > 0
                                   ? QStringLiteral("%1x%2")
                                         .arg(m_actualStreamWidth)
                                         .arg(m_actualStreamHeight)
                                   : QStringLiteral("unknown");
    return QStringLiteral(
               "PlaDesk diagnostic v1\n"
               "generatedUtc=%1\nappVersion=%2\nos=%3\narchitecture=%4\n"
               "ready=%5\nsending=%6\nreceiving=%7\nhasFrame=%8\n"
               "path=%9\nvideoRoute=%10\ncodec=%11\nhardwareCodec=%12\n"
               "rttMs=%13\nestimatedLatencyMs=%14\ncaptureMs=%15\nencodeMs=%16\n"
               "decodeMs=%17\npresentationMs=%18\nfps=%19\nsendBitrateBps=%20\n"
               "videoBufferedBytes=%21\ndroppedVideoFrames=%22\nadaptiveFps=%23\n"
               "adaptiveQuality=%24\nadaptiveScalePercent=%25\ndisplayMode=%26\n"
               "desktopSize=%27\nstreamSize=%28\ndesktopState=%29\n"
               "virtualDisplay=%30\nsecureDesktop=%31\nnativeGamepad=%32\n"
               "sessionStatus=%33\nsessionError=%34\nhasDiagnostic=%35\n")
        .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
             QCoreApplication::applicationVersion(), QSysInfo::prettyProductName(),
             QSysInfo::currentCpuArchitecture())
        .arg(m_ready ? 1 : 0)
        .arg(m_sending ? 1 : 0)
        .arg(m_receiving ? 1 : 0)
        .arg(m_hasFrame ? 1 : 0)
        .arg(m_pathLabel, m_videoRouteLabel, m_codecLabel)
        .arg(m_hardwareCodec ? 1 : 0)
        .arg(m_rttMs)
        .arg(m_estimatedLatencyMs)
        .arg(m_captureLatencyMs)
        .arg(m_encodeLatencyMs)
        .arg(m_decodeLatencyMs)
        .arg(m_presentationLatencyMs)
        .arg(m_actualVideoFps)
        .arg(m_sendBitrateBitsPerSecond)
        .arg(m_videoBufferedBytes)
        .arg(m_droppedVideoFrames)
        .arg(m_adaptiveFramesPerSecond)
        .arg(m_adaptiveJpegQuality)
        .arg(m_adaptiveScalePercent)
        .arg(m_actualDisplayMode, desktopSize, streamSize, m_actualDesktopState)
        .arg(m_virtualDisplayAvailable ? 1 : 0)
        .arg(m_secureDesktopAvailable ? 1 : 0)
        .arg(m_nativeGamepadAvailable ? 1 : 0)
        .arg(m_sessionConfigurationStatus, m_sessionErrorCode)
        .arg(m_diagnostic.isEmpty() ? 0 : 1);
}

bool AgentRemoteRuntime::exportDiagnosticSummary(const QUrl &destination) {
    if (!destination.isLocalFile() || destination.toLocalFile().isEmpty()) {
        setDiagnostic(QStringLiteral("诊断只能保存到本机普通文件。"));
        return false;
    }
    const QByteArray contents = diagnosticSummary().toUtf8();
    QSaveFile output(destination.toLocalFile());
    if (!output.open(QIODevice::WriteOnly) || output.write(contents) != contents.size() ||
        !output.commit()) {
        setDiagnostic(QStringLiteral("无法安全保存诊断摘要。"));
        return false;
    }
    setDiagnostic(QStringLiteral("诊断摘要已保存。"));
    return true;
}

void AgentRemoteRuntime::authenticatedTransportHandoff(AgentTransport *transport,
                                                       const AgentPeerRole role,
                                                       const quint64 generation) {
    static_cast<void>(handoff(transport, role, generation));
}

void AgentRemoteRuntime::controllerStateChanged() {
    // The Connected transition is emitted before the authenticated handoff,
    // so m_ready is false for it.  Every later state transition tears down the
    // media/input boundary and invalidates callbacks from the old generation.
    if (m_ready && m_controller)
        stopRuntime(QStringLiteral("已认证的 Agent 会话已结束。"));
}

bool AgentRemoteRuntime::handoff(AgentTransport *transport, const AgentPeerRole role,
                                 const std::uint64_t generation) {
    if (!transport || generation == 0 ||
        (role != AgentPeerRole::Controller && role != AgentPeerRole::Controlled)) {
        setDiagnostic(QStringLiteral("已拒绝无效的 Agent 会话移交。"));
        return false;
    }
    if (m_generation != 0 && generation <= m_generation) {
        setDiagnostic(QStringLiteral("已拒绝过期的 Agent 会话移交。"));
        return false;
    }

    stopRuntime();

    const auto epoch = ++m_epoch;
    m_generation = generation;
    m_role = role;
    m_hasRole = true;
    m_sessionTransport = transport;
    m_sessionControlConnection = QObject::connect(
        transport, &AgentTransport::controlMessage, this,
        [this, epoch](const QByteArray &payload) { processSessionControl(epoch, payload); });
    m_components->setCallbacks(
        [this, epoch](QImage image, const std::uint64_t frameId,
                      const std::uint64_t captureTimestampMicros) {
            handleFrame(epoch, std::move(image), frameId, captureTimestampMicros);
        },
        [this, epoch](QString message) { handleDiagnostic(epoch, std::move(message)); },
        [this, epoch](QString state) { handleDesktopState(epoch, std::move(state)); },
        [this, epoch] { handleLifecycle(epoch); },
        [this, epoch](const bool ready, const AgentSessionMode mode, QString error) {
            handleDisplayModeState(epoch, ready, mode, std::move(error));
        });

    if (!m_components->start(transport, role) || epoch != m_epoch) {
        if (epoch == m_epoch)
            stopRuntime(QStringLiteral("Agent 远控运行时无法启动。"));
        return false;
    }

    const bool sending = m_components->isSending();
    const bool receiving = m_components->isReceiving();
    if (role == AgentPeerRole::Controlled) {
        m_nativeGamepadAvailable = m_components->nativeGamepadAvailable();
        m_nativeGamepadBackend = m_components->nativeGamepadBackend();
        emit hostCapabilitiesChanged();
    }
    m_ready = true;
    if (m_sending != sending) {
        m_sending = sending;
        emit sendingChanged();
    }
    if (m_receiving != receiving) {
        m_receiving = receiving;
        emit receivingChanged();
    }
    emit readyChanged();
    const auto codecStatus = m_components->codecStatus();
    updateCodecStatus(codecStatus);
    refreshTelemetry();
    m_telemetryTimer.start();
    if (!codecStatus.unavailabilityReason.isEmpty())
        setDiagnostic(codecStatus.unavailabilityReason);
    if (m_receiving)
        m_firstFrameTimer.start();
    if (role == AgentPeerRole::Controlled) {
        sendControlledCapabilities();
        AgentSessionConfigure initial;
        initial.mode = m_components->displayMode();
        const QSize initialDesktopSize = m_components->desktopSize();
        initial.width = initialDesktopSize.isValid()
                            ? initialDesktopSize.width()
                            : AgentSessionProtocol::MinimumDimension;
        initial.height = initialDesktopSize.isValid()
                             ? initialDesktopSize.height()
                             : AgentSessionProtocol::MinimumDimension;
        initial.dpiScale = 100;
        initial.maxFps = 60;
        m_lastControlledRequest = initial;
        if (m_components->displayModeReady())
            sendControlledState(initial, true);
    }
    return true;
}

void AgentRemoteRuntime::stopRuntime(QString reason) {
    const bool hadActiveRuntime =
        m_hasRole || m_ready || m_sending || m_receiving || m_hasFrame || m_generation != 0;
    ++m_epoch;
    m_firstFrameTimer.stop();
    m_telemetryTimer.stop();
    m_firstFrameTimedOut = false;
    m_consecutiveBlackFrames = 0;
    m_blackFrameWarning = false;
    m_desktopStateWarning = false;
    m_controlledDesktopState = QStringLiteral("unknown");
    m_generation = 0;
    m_hasRole = false;
    QObject::disconnect(m_sessionControlConnection);
    m_sessionControlConnection = {};
    m_sessionTransport = nullptr;
    m_components->setCallbacks({}, {}, {}, {}, {});
    if (hadActiveRuntime)
        m_components->stop();

    const bool wasReady = m_ready;
    const bool wasSending = m_sending;
    const bool wasReceiving = m_receiving;
    const bool hadFrame = m_hasFrame;
    const bool hadMetadata = m_frameWidth != 0 || m_frameHeight != 0;
    m_ready = false;
    m_sending = false;
    m_receiving = false;
    m_hasFrame = false;
    m_frameWidth = 0;
    m_frameHeight = 0;
    if (wasReady)
        emit readyChanged();
    if (wasSending)
        emit sendingChanged();
    if (wasReceiving)
        emit receivingChanged();
    if (hadFrame)
        emit hasFrameChanged();
    if (hadMetadata)
        emit frameMetadataChanged();
    updateCodecStatus({});
    resetTelemetry();
    resetSessionProtocolState();
    setDiagnostic(sanitizeDiagnostic(std::move(reason)));
}

void AgentRemoteRuntime::handleFrame(const std::uint64_t epoch, QImage image,
                                     const std::uint64_t frameId,
                                     const std::uint64_t captureTimestampMicros) {
    Q_UNUSED(frameId)
    Q_UNUSED(captureTimestampMicros)
    if (epoch != m_epoch || !m_ready || !m_receiving || image.isNull())
        return;
    image.setDevicePixelRatio(1.0);
    if (image.format() != QImage::Format_RGBA8888)
        image = image.convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull())
        return;
    if (isNearlyBlackFrame(image)) {
        ++m_consecutiveBlackFrames;
        if (m_consecutiveBlackFrames >= 3 && !m_blackFrameWarning) {
            m_blackFrameWarning = true;
            const QString captureBackend = m_components->captureBackend();
            if (captureBackend.startsWith(QStringLiteral("wayland-portal"))) {
                const QString source = captureBackend.endsWith(QStringLiteral("-virtual"))
                                           ? QStringLiteral("Wayland 虚拟显示器")
                                           : QStringLiteral("Wayland 物理桌面");
                setDiagnostic(QStringLiteral("被控端 %1 正在发送纯黑画面；PlaDesk 正在等待"
                                             " PipeWire 采集恢复。")
                                  .arg(source));
            } else {
                setDiagnostic(QStringLiteral(
                    "被控端正在发送纯黑画面；PlaDesk 正在重试对应 Windows 桌面的原生采集。"));
            }
        }
    } else {
        m_consecutiveBlackFrames = 0;
        if (m_blackFrameWarning) {
            m_blackFrameWarning = false;
            setDiagnostic({});
        }
    }
    const bool dimensionsChanged = m_frameWidth != image.width() || m_frameHeight != image.height();
    const bool hadFrame = m_hasFrame;
    m_firstFrameTimer.stop();
    if (m_firstFrameTimedOut) {
        m_firstFrameTimedOut = false;
        if (!m_blackFrameWarning)
            setDiagnostic({});
    }
    m_hasFrame = true;
    m_frameWidth = image.width();
    m_frameHeight = image.height();
    if (!hadFrame)
        emit hasFrameChanged();
    if (dimensionsChanged)
        emit frameMetadataChanged();
    emit frameReady(image);
}

void AgentRemoteRuntime::firstFrameTimedOut() {
    if (!m_ready || !m_receiving || m_hasFrame)
        return;
    m_firstFrameTimedOut = true;
    const QString captureBackend = m_components->captureBackend();
    if (captureBackend.startsWith(QStringLiteral("wayland-portal"))) {
        const QString source = captureBackend.endsWith(QStringLiteral("-virtual"))
                                   ? QStringLiteral("Wayland 虚拟显示器")
                                   : QStringLiteral("Wayland 物理桌面");
        setDiagnostic(QStringLiteral("尚未收到被控端 %1 画面。请确认当前 Wayland 会话已允许"
                                     "屏幕采集，并等待 PipeWire 建立视频流。")
                          .arg(source));
    } else {
        setDiagnostic(QStringLiteral(
            "尚未收到被控端画面。请确认被控端 PlaDesk 保持运行，并允许屏幕采集。"));
    }
}

void AgentRemoteRuntime::refreshTelemetry() {
    if (!m_ready) {
        resetTelemetry();
        return;
    }

    const AgentTransport::Telemetry telemetry = m_components->telemetry();
    const AgentDesktopStream::AdaptiveSettings settings = m_components->effectiveSettings();
    const AgentDesktopStream::Telemetry stream = m_components->streamTelemetry();
    const QString pathLabel = pathLabelFor(telemetry.pathType);
    const qint64 rttMs = static_cast<qint64>(telemetry.rttMs);
    const std::uint64_t now = steadyMicros();
    const std::uint64_t frameCount = m_role == AgentPeerRole::Controlled ? stream.capturedFrames
                                                                         : stream.decodedFrames;
    int actualVideoFps = m_actualVideoFps;
    if (m_lastVideoSampleMicros != 0 && now > m_lastVideoSampleMicros &&
        frameCount >= m_lastVideoFrameCount) {
        const auto elapsed = now - m_lastVideoSampleMicros;
        actualVideoFps = static_cast<int>(std::min<std::uint64_t>(
            AgentSessionProtocol::MaximumFps,
            ((frameCount - m_lastVideoFrameCount) * 1'000'000U + elapsed / 2U) / elapsed));
    }
    m_lastVideoSampleMicros = now;
    m_lastVideoFrameCount = frameCount;

    if (m_role == AgentPeerRole::Controlled)
        sendControlledVideoTelemetry(stream, telemetry, actualVideoFps);

    const bool hasRemote = m_role == AgentPeerRole::Controller && m_hasRemoteVideoTelemetry;
    if (hasRemote)
        actualVideoFps = m_remoteVideoTelemetry.sourceFps;
    const qint64 captureLatencyMs = hasRemote
                                        ? millisecondsForMicros(static_cast<std::uint64_t>(
                                              m_remoteVideoTelemetry.captureMicros))
                                        : millisecondsForMicros(stream.captureDurationMicros);
    const qint64 encodeLatencyMs = hasRemote
                                       ? millisecondsForMicros(static_cast<std::uint64_t>(
                                             m_remoteVideoTelemetry.encodeQueueMicros +
                                             m_remoteVideoTelemetry.encodeMicros))
                                       : millisecondsForMicros(stream.encodeQueueMicros +
                                                               stream.encodeDurationMicros);
    const qint64 decodeLatencyMs = m_role == AgentPeerRole::Controller
                                       ? millisecondsForMicros(stream.decodeQueueMicros +
                                                               stream.decodeDurationMicros)
                                       : -1;
    const qint64 presentationLatencyMs = m_role == AgentPeerRole::Controller
                                             ? millisecondsForMicros(
                                                   stream.presentationQueueMicros)
                                             : -1;
    const QString route = hasRemote ? m_remoteVideoTelemetry.route : videoRouteToken(stream.route);
    const QString routeLabel = videoRouteLabelForToken(route);
    const qulonglong sendBitrate = hasRemote
                                       ? static_cast<qulonglong>(
                                             m_remoteVideoTelemetry.sendBitrateKbps) *
                                             1000U
                                       : static_cast<qulonglong>(
                                             telemetry.sendBitrateBitsPerSecond);
    const qulonglong bufferedBytes = hasRemote
                                         ? static_cast<qulonglong>(
                                               m_remoteVideoTelemetry.videoBufferedBytes)
                                         : static_cast<qulonglong>(telemetry.videoBufferedBytes);
    qulonglong droppedFrames = saturatedDropCount(telemetry) + streamDropCount(stream);
    if (hasRemote)
        droppedFrames += static_cast<qulonglong>(m_remoteVideoTelemetry.droppedFrames);
    qint64 estimatedLatencyMs = -1;
    if (hasRemote) {
        qint64 senderQueueMs = 0;
        if (m_remoteVideoTelemetry.videoBufferedBytes > 0 &&
            m_remoteVideoTelemetry.sendBitrateKbps > 0) {
            senderQueueMs = std::min<qint64>(
                2000, (static_cast<qint64>(m_remoteVideoTelemetry.videoBufferedBytes) * 8 +
                       m_remoteVideoTelemetry.sendBitrateKbps - 1) /
                          m_remoteVideoTelemetry.sendBitrateKbps);
        }
        estimatedLatencyMs = captureLatencyMs + encodeLatencyMs + senderQueueMs +
                             (rttMs >= 0 ? (rttMs + 1) / 2 : 0) + decodeLatencyMs +
                             presentationLatencyMs;
    }
    if (m_pathLabel == pathLabel && m_rttMs == rttMs && m_decodeLatencyMs == decodeLatencyMs &&
        m_estimatedLatencyMs == estimatedLatencyMs &&
        m_captureLatencyMs == captureLatencyMs && m_encodeLatencyMs == encodeLatencyMs &&
        m_presentationLatencyMs == presentationLatencyMs &&
        m_actualVideoFps == actualVideoFps && m_videoRouteLabel == routeLabel &&
        m_sendBitrateBitsPerSecond == sendBitrate && m_videoBufferedBytes == bufferedBytes &&
        m_droppedVideoFrames == droppedFrames &&
        m_adaptiveFramesPerSecond == settings.framesPerSecond &&
        m_adaptiveJpegQuality == settings.jpegQuality &&
        m_adaptiveScalePercent == settings.scalePercent) {
        return;
    }

    m_pathLabel = pathLabel;
    m_rttMs = rttMs;
    m_decodeLatencyMs = decodeLatencyMs;
    m_estimatedLatencyMs = estimatedLatencyMs;
    m_captureLatencyMs = captureLatencyMs;
    m_encodeLatencyMs = encodeLatencyMs;
    m_presentationLatencyMs = presentationLatencyMs;
    m_actualVideoFps = actualVideoFps;
    m_videoRouteLabel = routeLabel;
    m_sendBitrateBitsPerSecond = sendBitrate;
    m_videoBufferedBytes = bufferedBytes;
    m_droppedVideoFrames = droppedFrames;
    m_adaptiveFramesPerSecond = settings.framesPerSecond;
    m_adaptiveJpegQuality = settings.jpegQuality;
    m_adaptiveScalePercent = settings.scalePercent;
    emit telemetryChanged();
}

void AgentRemoteRuntime::resetTelemetry() {
    if (m_pathLabel == QStringLiteral("检测中") && m_rttMs == -1 && m_decodeLatencyMs == -1 &&
        m_estimatedLatencyMs == -1 && m_captureLatencyMs == -1 && m_encodeLatencyMs == -1 &&
        m_presentationLatencyMs == -1 && m_actualVideoFps == 0 &&
        m_videoRouteLabel == QStringLiteral("检测中") &&
        m_sendBitrateBitsPerSecond == 0 && m_videoBufferedBytes == 0 && m_droppedVideoFrames == 0 &&
        m_adaptiveFramesPerSecond == 0 && m_adaptiveJpegQuality == 0 &&
        m_adaptiveScalePercent == 0 && !m_hasRemoteVideoTelemetry &&
        m_lastVideoFrameCount == 0 && m_lastVideoSampleMicros == 0) {
        return;
    }

    m_pathLabel = QStringLiteral("检测中");
    m_rttMs = -1;
    m_decodeLatencyMs = -1;
    m_estimatedLatencyMs = -1;
    m_captureLatencyMs = -1;
    m_encodeLatencyMs = -1;
    m_presentationLatencyMs = -1;
    m_actualVideoFps = 0;
    m_videoRouteLabel = QStringLiteral("检测中");
    m_sendBitrateBitsPerSecond = 0;
    m_videoBufferedBytes = 0;
    m_droppedVideoFrames = 0;
    m_adaptiveFramesPerSecond = 0;
    m_adaptiveJpegQuality = 0;
    m_adaptiveScalePercent = 0;
    m_remoteVideoTelemetry = {};
    m_hasRemoteVideoTelemetry = false;
    m_lastVideoFrameCount = 0;
    m_lastVideoSampleMicros = 0;
    emit telemetryChanged();
}

void AgentRemoteRuntime::handleDiagnostic(const std::uint64_t epoch, QString message) {
    if (epoch != m_epoch)
        return;
    m_blackFrameWarning = false;
    updateCodecStatus(m_components->codecStatus());
    setDiagnostic(sanitizeDiagnostic(std::move(message)));
}

void AgentRemoteRuntime::handleDesktopState(const std::uint64_t epoch, QString state) {
    if (epoch != m_epoch || !m_ready || !m_hasRole || m_role != AgentPeerRole::Controlled)
        return;
    if (state != QStringLiteral("interactive") && state != QStringLiteral("locked") &&
        state != QStringLiteral("secure-desktop") && state != QStringLiteral("disconnected") &&
        state != QStringLiteral("unknown")) {
        state = QStringLiteral("unknown");
    }
    if (state == m_controlledDesktopState)
        return;
    m_controlledDesktopState = std::move(state);
    sendControlledState(m_lastControlledRequest, true);
}

void AgentRemoteRuntime::handleDisplayModeState(const std::uint64_t epoch, const bool ready,
                                                const AgentSessionMode mode, QString error) {
    if (epoch != m_epoch || !m_ready || !m_hasRole || m_role != AgentPeerRole::Controlled ||
        mode == AgentSessionMode::StreamScale)
        return;
    if (ready) {
        sendControlledState(m_lastControlledRequest, true);
        return;
    }
    if (!error.isEmpty())
        setDiagnostic(sanitizeDiagnostic(std::move(error)));
    sendControlledState(m_lastControlledRequest, false,
                        QStringLiteral("display-mode-apply-failed"));
}

void AgentRemoteRuntime::handleLifecycle(const std::uint64_t epoch) {
    if (epoch != m_epoch)
        return;
    stopRuntime(QStringLiteral("Agent 安全传输已结束。"));
}

void AgentRemoteRuntime::updateCodecStatus(const AgentMediaCodecStatus &status) {
    QString label = QStringLiteral("JPEG 回退");
    const bool hardware = status.hardwareAccelerated && (status.codec == AgentVideoCodec::H264 ||
                                                         status.codec == AgentVideoCodec::Hevc);
    if (hardware) {
        QString backendLabel = QStringLiteral("硬件");
        if (status.backend.contains(QStringLiteral("VAAPI"), Qt::CaseInsensitive))
            backendLabel = QStringLiteral("VAAPI");
        else if (status.backend.contains(QStringLiteral("Media Foundation"), Qt::CaseInsensitive) ||
                 status.backend.contains(QStringLiteral("_mf"), Qt::CaseInsensitive))
            backendLabel = QStringLiteral("Media Foundation");
        else if (status.backend.contains(QStringLiteral("NVENC"), Qt::CaseInsensitive))
            backendLabel = QStringLiteral("NVENC");
        else if (status.backend.contains(QStringLiteral("Quick Sync"), Qt::CaseInsensitive) ||
                 status.backend.contains(QStringLiteral("_qsv"), Qt::CaseInsensitive))
            backendLabel = QStringLiteral("Quick Sync");
        else if (status.backend.contains(QStringLiteral("AMF"), Qt::CaseInsensitive))
            backendLabel = QStringLiteral("AMF");
        label = QStringLiteral("%1 · %2").arg(status.codec == AgentVideoCodec::H264
                                                  ? QStringLiteral("H.264")
                                                  : QStringLiteral("HEVC"),
                                              backendLabel);
    }
    if (label == m_codecLabel && hardware == m_hardwareCodec)
        return;
    m_codecLabel = std::move(label);
    m_hardwareCodec = hardware;
    emit codecChanged();
}

void AgentRemoteRuntime::setDiagnostic(QString message) {
    message = sanitizeDiagnostic(std::move(message));
    if (m_diagnostic == message)
        return;
    m_diagnostic = std::move(message);
    emit diagnosticChanged();
}

bool AgentRemoteRuntime::inputReady() {
    if (m_ready && m_hasRole && m_role == AgentPeerRole::Controller) {
        if (m_actualDesktopState == QStringLiteral("disconnected")) {
            setDiagnostic(QStringLiteral("远端 Windows 会话已断开，暂时无法发送输入。"));
            return false;
        }
        const bool secureState = m_actualDesktopState == QStringLiteral("locked") ||
                                 m_actualDesktopState == QStringLiteral("secure-desktop");
        if (secureState && !m_secureDesktopAvailable) {
            setDiagnostic(QStringLiteral("被控端未启用 Windows 安全桌面输入组件。"));
            return false;
        }
        return true;
    }
    return rejectInput();
}

bool AgentRemoteRuntime::rejectInput() {
    setDiagnostic(QStringLiteral("只有通过认证的控制端会话才能发送 Agent 输入。"));
    return false;
}

bool AgentRemoteRuntime::sendPointerMove(const int x, const int y) {
    if (!inputReady() || !inUnsigned16Range(x) || !inUnsigned16Range(y)) {
        if (m_ready && m_hasRole && m_role == AgentPeerRole::Controller)
            setDiagnostic(QStringLiteral("已拒绝无效的鼠标坐标。"));
        return false;
    }
    const bool sent =
        m_components->sendPointerMove(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (!sent)
        setDiagnostic(QStringLiteral("Agent 输入命令未能发送。"));
    return sent;
}

bool AgentRemoteRuntime::sendPointerButton(const int button, const int action, const int buttons,
                                           const int x, const int y) {
    if (!inputReady() || !validButtonMask(button, action, buttons) || !inUnsigned16Range(x) ||
        !inUnsigned16Range(y)) {
        if (m_ready && m_hasRole && m_role == AgentPeerRole::Controller)
            setDiagnostic(QStringLiteral("已拒绝无效的鼠标按键输入。"));
        return false;
    }
    const bool sent = m_components->sendPointerButton(
        static_cast<AgentPointerButton>(button), static_cast<AgentButtonAction>(action),
        static_cast<std::uint8_t>(buttons), static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(y));
    if (!sent)
        setDiagnostic(QStringLiteral("Agent 输入命令未能发送。"));
    return sent;
}

bool AgentRemoteRuntime::sendWheel(const int horizontal, const int vertical, const int x,
                                   const int y) {
    if (!inputReady() || horizontal < -AgentInputProtocol::MaximumWheelDetents ||
        horizontal > AgentInputProtocol::MaximumWheelDetents ||
        vertical < -AgentInputProtocol::MaximumWheelDetents ||
        vertical > AgentInputProtocol::MaximumWheelDetents || (horizontal == 0 && vertical == 0) ||
        !inUnsigned16Range(x) || !inUnsigned16Range(y)) {
        if (m_ready && m_hasRole && m_role == AgentPeerRole::Controller)
            setDiagnostic(QStringLiteral("已拒绝无效的滚轮输入。"));
        return false;
    }
    const bool sent = m_components->sendWheel(
        static_cast<std::int16_t>(horizontal), static_cast<std::int16_t>(vertical),
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (!sent)
        setDiagnostic(QStringLiteral("Agent 输入命令未能发送。"));
    return sent;
}

bool AgentRemoteRuntime::sendUsbHidKey(const int usage, const int modifiers, const int action) {
    if (!inputReady() || !validHidUsage(usage) || modifiers < 0 ||
        modifiers > AgentInputProtocol::MaximumModifiers || action < 0 || action > 2) {
        if (m_ready && m_hasRole && m_role == AgentPeerRole::Controller)
            setDiagnostic(QStringLiteral("已拒绝无效的 USB HID 按键输入。"));
        return false;
    }
    const bool sent = m_components->sendKey(static_cast<std::uint16_t>(usage),
                                            static_cast<std::uint16_t>(modifiers),
                                            static_cast<AgentKeyAction>(action));
    if (!sent)
        setDiagnostic(QStringLiteral("Agent 输入命令未能发送。"));
    return sent;
}

bool AgentRemoteRuntime::sendText(const QString &text) {
    const QByteArray utf8 = text.toUtf8();
    if (!inputReady() || !validCommittedText(utf8)) {
        if (m_ready && m_hasRole && m_role == AgentPeerRole::Controller)
            setDiagnostic(QStringLiteral("已拒绝无效的 UTF-8 文本输入。"));
        return false;
    }
    const bool sent = m_components->sendText(utf8);
    if (!sent)
        setDiagnostic(QStringLiteral("Agent 输入命令未能发送。"));
    return sent;
}

bool AgentRemoteRuntime::sendReleaseAll() {
    if (!inputReady())
        return false;
    const bool sent = m_components->sendReleaseAll();
    if (!sent)
        setDiagnostic(QStringLiteral("Agent 输入命令未能发送。"));
    return sent;
}

bool AgentRemoteRuntime::requestSessionConfiguration(const QString &mode, const int width,
                                                     const int height, const int dpiScale,
                                                     const int maxFps) {
    if (!m_ready || !m_hasRole || m_role != AgentPeerRole::Controller || !m_sessionTransport) {
        setDiagnostic(QStringLiteral("只有通过认证的控制端会话才能调整远端显示。"));
        return false;
    }
    const auto parsedMode = sessionModeFromName(mode);
    AgentSessionConfigure request{
        parsedMode.value_or(AgentSessionMode::PhysicalMirror), width, height, dpiScale, maxFps,
        {QStringLiteral("h264"), QStringLiteral("jpeg")}};
    if (!parsedMode || !AgentSessionProtocol::encode(request)) {
        setDiagnostic(QStringLiteral("已拒绝无效的远端显示配置。"));
        return false;
    }
    const auto wire = AgentSessionProtocol::encode(request);
    if (!wire || !m_sessionTransport->sendControl(*wire)) {
        setDiagnostic(QStringLiteral("远端显示配置未能发送。"));
        return false;
    }
    const bool changed = m_sessionStateConfirmed ||
                         m_sessionConfigurationStatus != QStringLiteral("waiting") ||
                         !m_sessionErrorCode.isEmpty();
    m_sessionStateConfirmed = false;
    m_sessionConfigurationStatus = QStringLiteral("waiting");
    m_sessionErrorCode.clear();
    if (changed)
        emit sessionStateChanged();
    return true;
}

void AgentRemoteRuntime::processSessionControl(const std::uint64_t epoch,
                                               const QByteArray &payload) {
    if (epoch != m_epoch || !m_ready)
        return;
    const auto envelope = AgentSessionProtocol::decode(payload);
    if (!envelope)
        return;
    if (envelope->type == AgentSessionMessageType::HostCapabilities) {
        const bool virtualAvailable =
            envelope->capabilities.displayModes.contains(AgentSessionMode::VirtualDisplay);
        const bool secureAvailable = envelope->capabilities.secureDesktopCapability;
        const bool gamepadAvailable = envelope->capabilities.nativeGamepadCapability;
        if (m_virtualDisplayAvailable != virtualAvailable ||
            m_secureDesktopAvailable != secureAvailable ||
            m_nativeGamepadAvailable != gamepadAvailable) {
            m_virtualDisplayAvailable = virtualAvailable;
            m_secureDesktopAvailable = secureAvailable;
            m_nativeGamepadAvailable = gamepadAvailable;
            m_nativeGamepadBackend =
                gamepadAvailable ? QStringLiteral("远端原生虚拟手柄") : QString{};
            const bool secureState = m_actualDesktopState == QStringLiteral("locked") ||
                                     m_actualDesktopState == QStringLiteral("secure-desktop");
            if (secureState && secureAvailable) {
                m_desktopStateWarning = false;
                setDiagnostic(QStringLiteral("已进入远端 Windows 登录界面，可输入密码解锁。"));
            }
            emit hostCapabilitiesChanged();
        }
        return;
    }
    if (envelope->type == AgentSessionMessageType::SessionState) {
        if (m_role == AgentPeerRole::Controller)
            applySessionState(envelope->state);
        return;
    }
    if (envelope->type == AgentSessionMessageType::VideoTelemetry) {
        if (m_role == AgentPeerRole::Controller)
            applyRemoteVideoTelemetry(envelope->videoTelemetry);
        return;
    }
    if (envelope->type != AgentSessionMessageType::SessionConfigure ||
        m_role != AgentPeerRole::Controlled)
        return;
    m_lastControlledRequest = envelope->configure;
    QString error = sessionConfigurationError(envelope->configure.mode);
    if (envelope->configure.mode == AgentSessionMode::VirtualDisplay &&
        m_components->virtualDisplayAvailable()) {
        error.clear();
    }
    bool accepted = error.isEmpty();
    if (accepted && !m_components->setDisplayConfiguration(envelope->configure, &error)) {
        accepted = false;
        if (error.isEmpty())
            error = QStringLiteral("display-mode-apply-failed");
    }
    if (!accepted || m_components->displayModeReady())
        sendControlledState(envelope->configure, accepted, error);
}

void AgentRemoteRuntime::applyRemoteVideoTelemetry(const AgentVideoTelemetryReport &report) {
    m_remoteVideoTelemetry = report;
    m_hasRemoteVideoTelemetry = true;
    refreshTelemetry();
}

void AgentRemoteRuntime::applySessionState(const AgentSessionState &state) {
    const QString mode = sessionModeName(state.actualDisplayMode);
    const bool changed =
        !m_sessionStateConfirmed || m_sessionConfigurationStatus != state.status ||
        m_sessionErrorCode != state.errorCode || m_actualDisplayMode != mode ||
        m_actualDesktopWidth != state.actualWidth || m_actualDesktopHeight != state.actualHeight ||
        m_actualDesktopState != state.desktopState || m_actualStreamWidth != state.streamWidth ||
        m_actualStreamHeight != state.streamHeight;
    m_sessionStateConfirmed = true;
    m_sessionConfigurationStatus = state.status;
    m_sessionErrorCode = state.errorCode;
    m_actualDisplayMode = mode;
    m_actualDesktopWidth = state.actualWidth;
    m_actualDesktopHeight = state.actualHeight;
    m_actualDesktopState = state.desktopState;
    m_actualStreamWidth = state.streamWidth;
    m_actualStreamHeight = state.streamHeight;
    const bool secureState = state.desktopState == QStringLiteral("locked") ||
                             state.desktopState == QStringLiteral("secure-desktop");
    const bool unavailable = state.desktopState == QStringLiteral("disconnected") ||
                             (secureState && !m_secureDesktopAvailable);
    if (unavailable) {
        m_desktopStateWarning = true;
        setDiagnostic(state.desktopState == QStringLiteral("locked")
                          ? QStringLiteral("当前连接未接入被控端主机服务的安全桌面；请安装或重启 "
                                           "PlaDesk Host 服务后重新连接。")
                      : state.desktopState == QStringLiteral("secure-desktop")
                          ? QStringLiteral("当前连接未接入被控端主机服务的安全桌面，已阻止输入；请"
                                           "安装或重启服务后重新连接。")
                          : QStringLiteral("远端 Windows 会话已断开；正在等待会话恢复。"));
    } else if (secureState) {
        m_desktopStateWarning = false;
        setDiagnostic(QStringLiteral("已进入远端 Windows 登录界面，可输入密码解锁。"));
    } else if (m_desktopStateWarning) {
        m_desktopStateWarning = false;
        setDiagnostic({});
    }
    if (changed)
        emit sessionStateChanged();
}

void AgentRemoteRuntime::sendControlledCapabilities() {
    if (!m_sessionTransport)
        return;
    // This host has no IDD and makes no claim about a secure desktop. Its
    // adaptive sender is not a requested stream-scale implementation, so it
    // must not be advertised as one.
    AgentHostCapabilities capabilities = localHostCapabilities();
    if (m_components->virtualDisplayAvailable() &&
        !capabilities.displayModes.contains(AgentSessionMode::VirtualDisplay)) {
        capabilities.displayModes.append(AgentSessionMode::VirtualDisplay);
    }
    capabilities.nativeGamepadCapability = m_components->nativeGamepadAvailable();
    const auto wire = AgentSessionProtocol::encode(capabilities);
    if (wire)
        static_cast<void>(m_sessionTransport->sendControl(*wire));
}

void AgentRemoteRuntime::sendControlledState(const AgentSessionConfigure &request,
                                             const bool accepted, QString errorCode) {
    if (!m_sessionTransport)
        return;
    AgentSessionState state;
    state.requestedMode = request.mode;
    state.status = accepted ? QStringLiteral("applied") : QStringLiteral("rejected");
    state.errorCode = std::move(errorCode);
    // The current in-process capture path has no Windows session/secure desktop
    // observer.  Unknown is intentional; it must not be shown as interactive.
    state.desktopState = m_controlledDesktopState;
    state.actualDisplayMode = m_components->displayMode();
    const QSize desktopSize = m_components->desktopSize();
    if (desktopSize.isValid()) {
        state.actualWidth = desktopSize.width();
        state.actualHeight = desktopSize.height();
        state.streamWidth = desktopSize.width();
        state.streamHeight = desktopSize.height();
    }
    state.actualDpiScale = 100;
    state.activeCodec = activeCodecToken();
    state.captureBackend = m_components->captureBackend();
    const auto wire = AgentSessionProtocol::encode(state);
    if (wire)
        static_cast<void>(m_sessionTransport->sendControl(*wire));
}

void AgentRemoteRuntime::sendControlledVideoTelemetry(
    const AgentDesktopStream::Telemetry &stream,
    const AgentTransport::Telemetry &transport,
    const int sourceFps) {
    if (!m_sessionTransport || m_role != AgentPeerRole::Controlled)
        return;
    AgentVideoTelemetryReport report;
    report.route = videoRouteToken(stream.route);
    report.sourceFps = std::clamp(sourceFps, 0, AgentSessionProtocol::MaximumFps);
    report.captureMicros =
        boundedInt(stream.captureDurationMicros, AgentSessionProtocol::MaximumStageMicros);
    report.encodeQueueMicros =
        boundedInt(stream.encodeQueueMicros, AgentSessionProtocol::MaximumStageMicros);
    report.encodeMicros =
        boundedInt(stream.encodeDurationMicros, AgentSessionProtocol::MaximumStageMicros);
    report.encodedFrameBytes =
        boundedInt(stream.encodedFrameBytes, AgentSessionProtocol::MaximumEncodedFrameBytes);
    report.videoBufferedBytes =
        boundedInt(transport.videoBufferedBytes, AgentSessionProtocol::MaximumVideoBufferedBytes);
    report.sendBitrateKbps = boundedInt(
        transport.sendBitrateBitsPerSecond / 1000U,
        AgentSessionProtocol::MaximumSendBitrateKbps);
    const qulonglong dropped = saturatedDropCount(transport) + streamDropCount(stream);
    report.droppedFrames = boundedInt(dropped, std::numeric_limits<int>::max());
    const auto wire = AgentSessionProtocol::encode(report);
    if (wire)
        static_cast<void>(m_sessionTransport->sendControl(*wire));
}

void AgentRemoteRuntime::resetSessionProtocolState() {
    const bool changed =
        m_sessionStateConfirmed || m_sessionConfigurationStatus != QStringLiteral("waiting") ||
        !m_sessionErrorCode.isEmpty() || !m_actualDisplayMode.isEmpty() ||
        m_actualDesktopWidth != 0 || m_actualDesktopHeight != 0 ||
        !m_actualDesktopState.isEmpty() || m_actualStreamWidth != 0 || m_actualStreamHeight != 0 ||
        m_virtualDisplayAvailable || m_secureDesktopAvailable || m_nativeGamepadAvailable ||
        !m_nativeGamepadBackend.isEmpty();
    m_sessionStateConfirmed = false;
    m_sessionConfigurationStatus = QStringLiteral("waiting");
    m_sessionErrorCode.clear();
    m_actualDisplayMode.clear();
    m_actualDesktopWidth = 0;
    m_actualDesktopHeight = 0;
    m_actualDesktopState.clear();
    m_actualStreamWidth = 0;
    m_actualStreamHeight = 0;
    m_virtualDisplayAvailable = false;
    m_secureDesktopAvailable = false;
    m_nativeGamepadAvailable = false;
    m_nativeGamepadBackend.clear();
    if (changed) {
        emit sessionStateChanged();
        emit hostCapabilitiesChanged();
    }
}

std::optional<AgentSessionMode> AgentRemoteRuntime::sessionModeFromName(const QString &mode) {
    if (mode == QStringLiteral("physical-mirror"))
        return AgentSessionMode::PhysicalMirror;
    if (mode == QStringLiteral("virtual-display"))
        return AgentSessionMode::VirtualDisplay;
    if (mode == QStringLiteral("stream-scale"))
        return AgentSessionMode::StreamScale;
    return std::nullopt;
}

QString AgentRemoteRuntime::sessionConfigurationError(const AgentSessionMode mode) {
    switch (mode) {
    case AgentSessionMode::PhysicalMirror:
        return {};
    case AgentSessionMode::VirtualDisplay:
        return QStringLiteral("virtual-display-unavailable");
    case AgentSessionMode::StreamScale:
        return QStringLiteral("stream-scale-unavailable");
    }
    return QStringLiteral("unsupported-display-mode");
}

AgentHostCapabilities AgentRemoteRuntime::localHostCapabilities() {
    AgentHostCapabilities capabilities;
    capabilities.displayModes = {AgentSessionMode::PhysicalMirror};
    capabilities.codecs = {QStringLiteral("h264"), QStringLiteral("hevc"), QStringLiteral("jpeg")};
    capabilities.maxFps = 60;
    capabilities.streamScale = false;
#if defined(REMOTE_HAS_SECURE_DESKTOP_BRIDGE)
    capabilities.secureDesktopCapability = true;
#else
    capabilities.secureDesktopCapability = false;
#endif
    return capabilities;
}

QString AgentRemoteRuntime::sessionModeName(const AgentSessionMode mode) {
    switch (mode) {
    case AgentSessionMode::PhysicalMirror:
        return QStringLiteral("physical-mirror");
    case AgentSessionMode::VirtualDisplay:
        return QStringLiteral("virtual-display");
    case AgentSessionMode::StreamScale:
        return QStringLiteral("stream-scale");
    }
    return {};
}

QString AgentRemoteRuntime::activeCodecToken() const {
    if (m_codecLabel.contains(QStringLiteral("HEVC"), Qt::CaseInsensitive))
        return QStringLiteral("hevc");
    if (m_codecLabel.contains(QStringLiteral("H.264"), Qt::CaseInsensitive))
        return QStringLiteral("h264");
    return QStringLiteral("jpeg");
}

QString AgentRemoteRuntime::sanitizeDiagnostic(QString message) {
    message = message.trimmed();
    for (QChar &character : message) {
        if (character.isSpace() && character != QChar(' '))
            character = QChar(' ');
    }
    constexpr qsizetype MaximumDiagnosticCharacters = 512;
    if (message.size() > MaximumDiagnosticCharacters)
        message.truncate(MaximumDiagnosticCharacters);
    return message;
}

} // namespace remote::agent
