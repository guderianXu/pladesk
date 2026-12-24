#include "agent/AgentRemoteRuntime.h"
#include "agent/AgentSessionProtocol.h"
#include "agent/AgentWaylandHeadlessPolicy.h"

#include "agent/AgentTransport.h"

#include <QSignalSpy>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <utility>
#include <vector>

using namespace remote::agent;

namespace {

class FakeComponents final : public AgentRemoteRuntimeComponents {
  public:
    bool start(AgentTransport *transport, const AgentPeerRole role) override {
        ++startCount;
        startedTransport = transport;
        startedRole = role;
        sending = role == AgentPeerRole::Controlled;
        receiving = role == AgentPeerRole::Controller;
        return allowStart && transport != nullptr;
    }

    void stop() override {
        ++stopCount;
        releasedOnStop = true;
        sending = false;
        receiving = false;
    }

    [[nodiscard]] bool isSending() const noexcept override {
        return sending;
    }
    [[nodiscard]] bool isReceiving() const noexcept override {
        return receiving;
    }
    [[nodiscard]] AgentMediaCodecStatus codecStatus() const override {
        return status;
    }
    [[nodiscard]] AgentTransport::Telemetry telemetry() const override {
        return telemetrySnapshot;
    }
    [[nodiscard]] AgentDesktopStream::AdaptiveSettings effectiveSettings() const override {
        return effectiveSettingsSnapshot;
    }
    [[nodiscard]] AgentDesktopStream::Telemetry streamTelemetry() const override {
        return streamTelemetrySnapshot;
    }
    [[nodiscard]] bool virtualDisplayAvailable() const noexcept override {
        return virtualAvailable;
    }
    bool setDisplayMode(const AgentSessionMode mode, QString *error) override {
        ++displayModeSetCount;
        lastDisplayMode = mode;
        if (mode == AgentSessionMode::VirtualDisplay && !virtualAvailable) {
            if (error)
                *error = QStringLiteral("virtual-display-unavailable");
            return false;
        }
        currentDisplayMode = mode;
        return displayModeSetResult;
    }
    bool setDisplayConfiguration(const AgentSessionConfigure &configuration,
                                 QString *error) override {
        lastDisplayConfiguration = configuration;
        return setDisplayMode(configuration.mode, error);
    }
    [[nodiscard]] AgentSessionMode displayMode() const noexcept override {
        return currentDisplayMode;
    }
    [[nodiscard]] QSize desktopSize() const override {
        return reportedDesktopSize;
    }
    [[nodiscard]] QString captureBackend() const override {
        return currentDisplayMode == AgentSessionMode::VirtualDisplay
                   ? QStringLiteral("wayland-portal-virtual")
                   : QStringLiteral("test-capture");
    }

    bool sendPointerMove(const std::uint16_t x, const std::uint16_t y) override {
        ++pointerMoveCount;
        lastX = x;
        lastY = y;
        return sendResult;
    }

    bool sendPointerButton(const AgentPointerButton button, const AgentButtonAction action,
                           const std::uint8_t buttons, const std::uint16_t x,
                           const std::uint16_t y) override {
        ++pointerButtonCount;
        lastButton = button;
        lastButtonAction = action;
        lastButtons = buttons;
        lastX = x;
        lastY = y;
        return sendResult;
    }

    bool sendWheel(const std::int16_t horizontal, const std::int16_t vertical,
                   const std::uint16_t x, const std::uint16_t y) override {
        ++wheelCount;
        lastHorizontal = horizontal;
        lastVertical = vertical;
        lastX = x;
        lastY = y;
        return sendResult;
    }

    bool sendKey(const std::uint16_t usage, const std::uint16_t modifiers,
                 const AgentKeyAction action) override {
        ++keyCount;
        lastUsage = usage;
        lastModifiers = modifiers;
        lastKeyAction = action;
        return sendResult;
    }

    bool sendText(QByteArray utf8) override {
        ++textCount;
        lastText = std::move(utf8);
        return sendResult;
    }

    bool sendReleaseAll() override {
        ++releaseCount;
        return sendResult;
    }

    void setCallbacks(FrameCallback frame, DiagnosticCallback diagnostic,
                      DesktopStateCallback desktopState, LifecycleCallback lifecycle,
                      DisplayModeCallback displayMode) override {
        if (frame)
            retiredFrames.push_back(frame);
        if (diagnostic)
            retiredDiagnostics.push_back(diagnostic);
        if (lifecycle)
            retiredLifecycles.push_back(lifecycle);
        m_frame = std::move(frame);
        m_diagnostic = std::move(diagnostic);
        m_desktopState = std::move(desktopState);
        m_lifecycle = std::move(lifecycle);
        m_displayMode = std::move(displayMode);
    }

    void emitFrame(const QImage &image) {
        if (m_frame)
            m_frame(image, 7, 1234);
    }

    void emitRetiredFrame(const QImage &image, const std::size_t index = 0) {
        if (index < retiredFrames.size())
            retiredFrames[index](image, 8, 5678);
    }

    void emitDiagnostic(QString message) {
        if (m_diagnostic)
            m_diagnostic(std::move(message));
    }

    void emitDesktopState(QString state) {
        if (m_desktopState)
            m_desktopState(std::move(state));
    }

    void emitLifecycle() {
        if (m_lifecycle)
            m_lifecycle();
    }

    bool allowStart = true;
    bool sendResult = true;
    AgentTransport *startedTransport = nullptr;
    AgentPeerRole startedRole = AgentPeerRole::Controller;
    AgentMediaCodecStatus status;
    AgentTransport::Telemetry telemetrySnapshot;
    AgentDesktopStream::AdaptiveSettings effectiveSettingsSnapshot;
    AgentDesktopStream::Telemetry streamTelemetrySnapshot;
    int startCount = 0;
    int stopCount = 0;
    int pointerMoveCount = 0;
    int pointerButtonCount = 0;
    int wheelCount = 0;
    int keyCount = 0;
    int textCount = 0;
    int releaseCount = 0;
    bool releasedOnStop = false;
    bool sending = false;
    bool receiving = false;
    bool virtualAvailable = false;
    bool displayModeSetResult = true;
    int displayModeSetCount = 0;
    AgentSessionMode lastDisplayMode = AgentSessionMode::PhysicalMirror;
    AgentSessionMode currentDisplayMode = AgentSessionMode::PhysicalMirror;
    AgentSessionConfigure lastDisplayConfiguration;
    QSize reportedDesktopSize;
    std::uint16_t lastX = 0;
    std::uint16_t lastY = 0;
    AgentPointerButton lastButton = AgentPointerButton::Primary;
    AgentButtonAction lastButtonAction = AgentButtonAction::Release;
    std::uint8_t lastButtons = 0;
    std::int16_t lastHorizontal = 0;
    std::int16_t lastVertical = 0;
    std::uint16_t lastUsage = 0;
    std::uint16_t lastModifiers = 0;
    AgentKeyAction lastKeyAction = AgentKeyAction::Release;
    QByteArray lastText;

  private:
    FrameCallback m_frame;
    DiagnosticCallback m_diagnostic;
    DesktopStateCallback m_desktopState;
    LifecycleCallback m_lifecycle;
    DisplayModeCallback m_displayMode;
    std::vector<FrameCallback> retiredFrames;
    std::vector<DiagnosticCallback> retiredDiagnostics;
    std::vector<LifecycleCallback> retiredLifecycles;
};

struct RuntimeFixture {
    RuntimeFixture()
        : components(std::make_unique<FakeComponents>()), fake(components.get()),
          runtime(nullptr, std::move(components)), transport(AgentPeerRole::Controller) {}

    std::unique_ptr<FakeComponents> components;
    FakeComponents *fake;
    AgentRemoteRuntime runtime;
    AgentTransport transport;
};

} // namespace

class AgentRemoteRuntimeTest final : public QObject {
    Q_OBJECT

  private slots:
    void noAuthenticationAndPropertySurface();
    void roleSpecificStartAndReplacement();
    void frameForwardingAndStaleGeneration();
    void lifecycleTeardownAndRelease();
    void controllerInputDelegationAndControlledRejection();
    void codecStatusAndSanitizedDiagnostic();
    void hardwareCodecBackendLabels();
    void telemetryPropertiesRefreshAndReset();
    void videoTelemetryProtocolIsStrictAndBounded();
    void diagnosticExportIsLocalAndExcludesFreeText();
    void firstFrameTimeoutExplainsBlackScreen();
    void waylandFirstFrameTimeoutExplainsPortalState();
    void repeatedBlackFramesExplainCaptureFailure();
    void sessionProtocolIsStrictAndStateIsRemoteConfirmed();
    void sessionProtocolRejectsMalformedAndUnsupportedModes();
    void controlledVirtualDisplayUsesRuntimeCapability();
    void waylandHeadlessPolicySelectsVirtualSource();
};

void AgentRemoteRuntimeTest::noAuthenticationAndPropertySurface() {
    RuntimeFixture fixture;
    QVERIFY(!fixture.runtime.ready());
    QVERIFY(!fixture.runtime.sending());
    QVERIFY(!fixture.runtime.receiving());
    QVERIFY(!fixture.runtime.hasFrame());
    QVERIFY(!fixture.runtime.sendPointerMove(1, 2));
    QVERIFY(!fixture.runtime.sendText(QStringLiteral("blocked")));

    const QMetaObject *meta = fixture.runtime.metaObject();
    QCOMPARE(meta->indexOfProperty("transport"), -1);
    QCOMPARE(meta->indexOfProperty("keys"), -1);
    QCOMPARE(meta->indexOfProperty("text"), -1);
    QCOMPARE(meta->indexOfProperty("ready") >= 0, true);
    QCOMPARE(meta->indexOfProperty("codecLabel") >= 0, true);
    QCOMPARE(meta->indexOfProperty("diagnostic") >= 0, true);
}

void AgentRemoteRuntimeTest::roleSpecificStartAndReplacement() {
    RuntimeFixture fixture;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 1));
    QCOMPARE(fixture.fake->startCount, 1);
    QCOMPARE(fixture.fake->startedRole, AgentPeerRole::Controller);
    QVERIFY(fixture.runtime.ready());
    QVERIFY(!fixture.runtime.sending());
    QVERIFY(fixture.runtime.receiving());

    QVERIFY(!fixture.runtime.handoff(nullptr, AgentPeerRole::Controller, 2));
    QVERIFY(fixture.runtime.ready());
    QCOMPARE(fixture.fake->stopCount, 0);
    QVERIFY(!fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 1));
    QVERIFY(fixture.runtime.ready());
    QCOMPARE(fixture.fake->stopCount, 0);

    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controlled, 2));
    QCOMPARE(fixture.fake->stopCount, 1);
    QCOMPARE(fixture.fake->startCount, 2);
    QCOMPARE(fixture.fake->startedRole, AgentPeerRole::Controlled);
    QVERIFY(fixture.runtime.ready());
    QVERIFY(fixture.runtime.sending());
    QVERIFY(!fixture.runtime.receiving());
    QVERIFY(!fixture.runtime.hasFrame());
}

void AgentRemoteRuntimeTest::frameForwardingAndStaleGeneration() {
    RuntimeFixture fixture;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 3));
    QSignalSpy frameSpy(&fixture.runtime, &AgentRemoteRuntime::frameReady);
    const QImage image(11, 7, QImage::Format_RGB32);
    fixture.fake->emitFrame(image);
    QCOMPARE(frameSpy.count(), 1);
    QVERIFY(fixture.runtime.hasFrame());
    QCOMPARE(fixture.runtime.frameWidth(), 11);
    QCOMPARE(fixture.runtime.frameHeight(), 7);

    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 4));
    QVERIFY(!fixture.runtime.hasFrame());
    fixture.fake->emitRetiredFrame(QImage(17, 13, QImage::Format_RGB32));
    QCOMPARE(frameSpy.count(), 1);
    QCOMPARE(fixture.runtime.frameWidth(), 0);
    QCOMPARE(fixture.runtime.frameHeight(), 0);
}

void AgentRemoteRuntimeTest::lifecycleTeardownAndRelease() {
    RuntimeFixture fixture;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controlled, 5));
    QVERIFY(fixture.runtime.ready());
    fixture.fake->emitLifecycle();
    QVERIFY(!fixture.runtime.ready());
    QVERIFY(!fixture.runtime.sending());
    QVERIFY(!fixture.runtime.receiving());
    QCOMPARE(fixture.fake->stopCount, 1);
    QVERIFY(fixture.fake->releasedOnStop);

    {
        auto components = std::make_unique<FakeComponents>();
        FakeComponents *fake = components.get();
        AgentRemoteRuntime runtime(nullptr, std::move(components));
        QVERIFY(runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 6));
        QCOMPARE(fake->stopCount, 0);
    }
    // Destruction of the nested runtime has stopped its component; the outer
    // runtime remains independently usable.
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 7));
}

void AgentRemoteRuntimeTest::controllerInputDelegationAndControlledRejection() {
    RuntimeFixture fixture;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 8));
    QVERIFY(fixture.runtime.sendPointerMove(12, 34));
    QCOMPARE(fixture.fake->pointerMoveCount, 1);
    QCOMPARE(fixture.fake->lastX, static_cast<std::uint16_t>(12));
    QVERIFY(fixture.runtime.sendPointerButton(1, 1, 1, 12, 34));
    QVERIFY(fixture.runtime.sendWheel(-2, 1, 12, 34));
    QVERIFY(fixture.runtime.sendUsbHidKey(0x04, 2, 1));
    QVERIFY(fixture.runtime.sendText(QStringLiteral("hello")));
    QVERIFY(fixture.runtime.sendReleaseAll());
    QCOMPARE(fixture.fake->pointerButtonCount, 1);
    QCOMPARE(fixture.fake->wheelCount, 1);
    QCOMPARE(fixture.fake->keyCount, 1);
    QCOMPARE(fixture.fake->textCount, 1);
    QCOMPARE(fixture.fake->releaseCount, 1);

    QVERIFY(!fixture.runtime.sendPointerMove(-1, 3));
    QVERIFY(!fixture.runtime.sendWheel(0, 0, 1, 1));

    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controlled, 9));
    const int moves = fixture.fake->pointerMoveCount;
    QVERIFY(!fixture.runtime.sendPointerMove(1, 2));
    QCOMPARE(fixture.fake->pointerMoveCount, moves);
    QVERIFY(fixture.runtime.diagnostic().contains(QStringLiteral("认证的控制端")));
}

void AgentRemoteRuntimeTest::codecStatusAndSanitizedDiagnostic() {
    RuntimeFixture fixture;
    fixture.fake->status = {
        AgentVideoCodec::H264, QStringLiteral("FFmpeg VAAPI (h264_vaapi)"), true, {}};
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 10));
    QCOMPARE(fixture.runtime.codecLabel(), QStringLiteral("H.264 · VAAPI"));
    QVERIFY(fixture.runtime.hardwareCodec());

    fixture.fake->emitDiagnostic(QStringLiteral("codec fallback\ninternal detail"));
    QCOMPARE(fixture.runtime.diagnostic(), QStringLiteral("codec fallback internal detail"));

    fixture.fake->status = {AgentVideoCodec::Jpeg, QStringLiteral("Qt JPEG fallback"), false,
                            QStringLiteral("hardware unavailable")};
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 11));
    QCOMPARE(fixture.runtime.codecLabel(), QStringLiteral("JPEG 回退"));
    QVERIFY(!fixture.runtime.hardwareCodec());
    QCOMPARE(fixture.runtime.diagnostic(), QStringLiteral("hardware unavailable"));
}

void AgentRemoteRuntimeTest::hardwareCodecBackendLabels() {
    struct HardwareBackendCase {
        AgentVideoCodec codec;
        QString backend;
        QString expectedLabel;
    };
    const HardwareBackendCase cases[] = {
        {AgentVideoCodec::H264, QStringLiteral("FFmpeg VAAPI (h264_vaapi)"),
         QStringLiteral("H.264 · VAAPI")},
        {AgentVideoCodec::H264, QStringLiteral("FFmpeg Media Foundation H.264 (h264_mf)"),
         QStringLiteral("H.264 · Media Foundation")},
        {AgentVideoCodec::H264, QStringLiteral("FFmpeg NVIDIA NVENC H.264 (h264_nvenc)"),
         QStringLiteral("H.264 · NVENC")},
        {AgentVideoCodec::H264, QStringLiteral("FFmpeg Intel Quick Sync H.264 (h264_qsv)"),
         QStringLiteral("H.264 · Quick Sync")},
        {AgentVideoCodec::H264, QStringLiteral("FFmpeg AMD AMF H.264 (h264_amf)"),
         QStringLiteral("H.264 · AMF")},
        {AgentVideoCodec::Hevc, QStringLiteral("FFmpeg Media Foundation HEVC (hevc_mf)"),
         QStringLiteral("HEVC · Media Foundation")},
        {AgentVideoCodec::H264, QStringLiteral("FFmpeg vendor_hardware_encoder"),
         QStringLiteral("H.264 · 硬件")},
    };

    RuntimeFixture fixture;
    std::uint64_t generation = 20;
    for (const HardwareBackendCase &testCase : cases) {
        fixture.fake->status = {testCase.codec, testCase.backend, true, {}};
        QVERIFY(
            fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, generation++));
        QCOMPARE(fixture.runtime.codecLabel(), testCase.expectedLabel);
        QVERIFY(fixture.runtime.hardwareCodec());
    }
}

void AgentRemoteRuntimeTest::telemetryPropertiesRefreshAndReset() {
    RuntimeFixture fixture;
    const QMetaObject *meta = fixture.runtime.metaObject();
    QVERIFY(meta->indexOfProperty("pathLabel") >= 0);
    QVERIFY(meta->indexOfProperty("rttMs") >= 0);
    QVERIFY(meta->indexOfProperty("decodeLatencyMs") >= 0);
    QVERIFY(meta->indexOfProperty("estimatedLatencyMs") >= 0);
    QVERIFY(meta->indexOfProperty("captureLatencyMs") >= 0);
    QVERIFY(meta->indexOfProperty("encodeLatencyMs") >= 0);
    QVERIFY(meta->indexOfProperty("presentationLatencyMs") >= 0);
    QVERIFY(meta->indexOfProperty("actualVideoFps") >= 0);
    QVERIFY(meta->indexOfProperty("videoRouteLabel") >= 0);
    QVERIFY(meta->indexOfProperty("sendBitrate") >= 0);
    QVERIFY(meta->indexOfProperty("sendBitrateBitsPerSecond") >= 0);
    QVERIFY(meta->indexOfProperty("videoBuffered") >= 0);
    QVERIFY(meta->indexOfProperty("videoBufferedBytes") >= 0);
    QVERIFY(meta->indexOfProperty("droppedVideo") >= 0);
    QVERIFY(meta->indexOfProperty("droppedVideoFrames") >= 0);
    QVERIFY(meta->indexOfProperty("adaptiveFps") >= 0);
    QVERIFY(meta->indexOfProperty("adaptiveFramesPerSecond") >= 0);
    QVERIFY(meta->indexOfProperty("adaptiveQuality") >= 0);
    QVERIFY(meta->indexOfProperty("adaptiveJpegQuality") >= 0);
    QVERIFY(meta->indexOfProperty("adaptiveScale") >= 0);
    QVERIFY(meta->indexOfProperty("adaptiveScalePercent") >= 0);

    fixture.fake->telemetrySnapshot = {
        AgentTransport::PathType::TurnUdp, 43, 1'536'000, 2'621'440, 3, 8};
    fixture.fake->effectiveSettingsSnapshot = {24, 66, 75};
    fixture.fake->streamTelemetrySnapshot.route = AgentDesktopStream::VideoRoute::DataChannel;
    fixture.fake->streamTelemetrySnapshot.decodedFrames = 10;
    fixture.fake->streamTelemetrySnapshot.decodeQueueMicros = 2'000;
    fixture.fake->streamTelemetrySnapshot.decodeDurationMicros = 3'000;
    fixture.fake->streamTelemetrySnapshot.presentationQueueMicros = 1'000;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 15));
    QCOMPARE(fixture.runtime.pathLabel(), QStringLiteral("TURN UDP"));
    QCOMPARE(fixture.runtime.rttMs(), qint64(43));
    QCOMPARE(fixture.runtime.sendBitrateBitsPerSecond(), qulonglong(1'536'000));
    QCOMPARE(fixture.runtime.videoBufferedBytes(), qulonglong(2'621'440));
    QCOMPARE(fixture.runtime.droppedVideoFrames(), qulonglong(11));
    QCOMPARE(fixture.runtime.adaptiveFramesPerSecond(), 24);
    QCOMPARE(fixture.runtime.adaptiveJpegQuality(), 66);
    QCOMPARE(fixture.runtime.adaptiveScalePercent(), 75);
    QCOMPARE(fixture.runtime.decodeLatencyMs(), qint64(5));
    QCOMPARE(fixture.runtime.presentationLatencyMs(), qint64(1));
    QCOMPARE(fixture.runtime.videoRouteLabel(), QStringLiteral("DataChannel 回退"));

    AgentVideoTelemetryReport remoteTelemetry;
    remoteTelemetry.route = QStringLiteral("rtp");
    remoteTelemetry.sourceFps = 55;
    remoteTelemetry.captureMicros = 2'000;
    remoteTelemetry.encodeQueueMicros = 1'000;
    remoteTelemetry.encodeMicros = 4'000;
    remoteTelemetry.encodedFrameBytes = 80'000;
    remoteTelemetry.videoBufferedBytes = 125'000;
    remoteTelemetry.sendBitrateKbps = 1'000;
    remoteTelemetry.droppedFrames = 7;
    const auto remoteWire = AgentSessionProtocol::encode(remoteTelemetry);
    QVERIFY(remoteWire.has_value());
    QVERIFY(QMetaObject::invokeMethod(&fixture.transport, "controlMessage", Qt::DirectConnection,
                                      Q_ARG(QByteArray, *remoteWire)));
    QCOMPARE(fixture.runtime.videoRouteLabel(), QStringLiteral("RTP/SRTP"));
    QCOMPARE(fixture.runtime.actualVideoFps(), 55);
    QCOMPARE(fixture.runtime.captureLatencyMs(), qint64(2));
    QCOMPARE(fixture.runtime.encodeLatencyMs(), qint64(5));
    QCOMPARE(fixture.runtime.estimatedLatencyMs(), qint64(1'035));
    QCOMPARE(fixture.runtime.sendBitrateBitsPerSecond(), qulonglong(1'000'000));
    QCOMPARE(fixture.runtime.videoBufferedBytes(), qulonglong(125'000));
    QCOMPARE(fixture.runtime.droppedVideoFrames(), qulonglong(18));

    QSignalSpy telemetrySpy(&fixture.runtime, &AgentRemoteRuntime::telemetryChanged);
    fixture.fake->telemetrySnapshot = {AgentTransport::PathType::TurnTcp, 18, 800'000, 1024, 4, 9};
    fixture.fake->effectiveSettingsSnapshot = {20, 58, 60};
    QVERIFY(QMetaObject::invokeMethod(&fixture.runtime, "refreshTelemetry", Qt::DirectConnection));
    QCOMPARE(telemetrySpy.count(), 1);
    QCOMPARE(fixture.runtime.pathLabel(), QStringLiteral("TURN TCP"));
    // Sender-reported drops remain part of the end-to-end total while local
    // transport counters continue to advance.
    QCOMPARE(fixture.runtime.droppedVideoFrames(), qulonglong(20));

    fixture.fake->emitLifecycle();
    QCOMPARE(fixture.runtime.pathLabel(), QStringLiteral("检测中"));
    QCOMPARE(fixture.runtime.rttMs(), qint64(-1));
    QCOMPARE(fixture.runtime.decodeLatencyMs(), qint64(-1));
    QCOMPARE(fixture.runtime.sendBitrateBitsPerSecond(), qulonglong(0));
    QCOMPARE(fixture.runtime.videoBufferedBytes(), qulonglong(0));
    QCOMPARE(fixture.runtime.droppedVideoFrames(), qulonglong(0));
    QCOMPARE(fixture.runtime.adaptiveFramesPerSecond(), 0);
    QCOMPARE(fixture.runtime.adaptiveJpegQuality(), 0);
    QCOMPARE(fixture.runtime.adaptiveScalePercent(), 0);
    QCOMPARE(fixture.runtime.estimatedLatencyMs(), qint64(-1));
    QCOMPARE(fixture.runtime.captureLatencyMs(), qint64(-1));
    QCOMPARE(fixture.runtime.encodeLatencyMs(), qint64(-1));
    QCOMPARE(fixture.runtime.presentationLatencyMs(), qint64(-1));
    QCOMPARE(fixture.runtime.actualVideoFps(), 0);
    QCOMPARE(fixture.runtime.videoRouteLabel(), QStringLiteral("检测中"));
}

void AgentRemoteRuntimeTest::videoTelemetryProtocolIsStrictAndBounded() {
    AgentVideoTelemetryReport report;
    report.route = QStringLiteral("rtp");
    report.sourceFps = 60;
    report.captureMicros = 2'500;
    report.encodeQueueMicros = 500;
    report.encodeMicros = 4'000;
    report.encodedFrameBytes = 100'000;
    report.videoBufferedBytes = 64'000;
    report.sendBitrateKbps = 8'000;
    report.droppedFrames = 3;
    const auto wire = AgentSessionProtocol::encode(report);
    QVERIFY(wire.has_value());
    const auto decoded = AgentSessionProtocol::decode(*wire);
    QVERIFY(decoded.has_value());
    QCOMPARE(decoded->type, AgentSessionMessageType::VideoTelemetry);
    QCOMPARE(decoded->videoTelemetry.route, QStringLiteral("rtp"));
    QCOMPARE(decoded->videoTelemetry.sourceFps, 60);
    QCOMPARE(decoded->videoTelemetry.encodeMicros, 4'000);

    QByteArray badRoute = *wire;
    badRoute.replace("\"route\":\"rtp\"", "\"route\":\"udp\"");
    QVERIFY(!AgentSessionProtocol::decode(badRoute).has_value());
    QByteArray negative = *wire;
    negative.replace("\"captureMicros\":2500", "\"captureMicros\":-1");
    QVERIFY(!AgentSessionProtocol::decode(negative).has_value());
    QByteArray unknownField = *wire;
    unknownField.replace("\"route\":", "\"unknown\":1,\"route\":");
    QVERIFY(!AgentSessionProtocol::decode(unknownField).has_value());
    report.encodeMicros = AgentSessionProtocol::MaximumStageMicros + 1;
    QVERIFY(!AgentSessionProtocol::encode(report).has_value());
}

void AgentRemoteRuntimeTest::diagnosticExportIsLocalAndExcludesFreeText() {
    RuntimeFixture fixture;
    fixture.fake->status = {
        AgentVideoCodec::H264, QStringLiteral("FFmpeg VAAPI (h264_vaapi)"), true, {}};
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 70));
    fixture.fake->emitDiagnostic(
        QStringLiteral("account=sample-account https://203.0.113.10 token=secret"));

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("pladesk-diagnostic.txt"));
    QVERIFY(fixture.runtime.exportDiagnosticSummary(QUrl::fromLocalFile(path)));
    QFile output(path);
    QVERIFY(output.open(QIODevice::ReadOnly));
    const QByteArray contents = output.readAll();
    QVERIFY(contents.contains("PlaDesk diagnostic v1"));
    QVERIFY(contents.contains("codec=H.264"));
    QVERIFY(contents.contains("hasDiagnostic=1"));
    QVERIFY(!contents.contains("sample-account"));
    QVERIFY(!contents.contains("203.0.113.10"));
    QVERIFY(!contents.contains("secret"));

    QVERIFY(!fixture.runtime.exportDiagnosticSummary(
        QUrl(QStringLiteral("https://remote.invalid/diagnostic.txt"))));
}

void AgentRemoteRuntimeTest::firstFrameTimeoutExplainsBlackScreen() {
    RuntimeFixture fixture;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 12));
    QVERIFY(
        QMetaObject::invokeMethod(&fixture.runtime, "firstFrameTimedOut", Qt::DirectConnection));
    QVERIFY(fixture.runtime.diagnostic().contains(QStringLiteral("尚未收到被控端画面")));

    QImage frame(8, 6, QImage::Format_RGB32);
    frame.fill(Qt::blue);
    fixture.fake->emitFrame(frame);
    QVERIFY(fixture.runtime.hasFrame());
    QVERIFY(fixture.runtime.diagnostic().isEmpty());

    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controlled, 13));
    QVERIFY(
        QMetaObject::invokeMethod(&fixture.runtime, "firstFrameTimedOut", Qt::DirectConnection));
    QVERIFY(fixture.runtime.diagnostic().isEmpty());
}

void AgentRemoteRuntimeTest::waylandFirstFrameTimeoutExplainsPortalState() {
    RuntimeFixture fixture;
    fixture.fake->currentDisplayMode = AgentSessionMode::VirtualDisplay;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 121));
    QVERIFY(QMetaObject::invokeMethod(&fixture.runtime, "firstFrameTimedOut",
                                      Qt::DirectConnection));
    QVERIFY(fixture.runtime.diagnostic().contains(QStringLiteral("Wayland")));
    QVERIFY(fixture.runtime.diagnostic().contains(QStringLiteral("虚拟显示器")));
}

void AgentRemoteRuntimeTest::repeatedBlackFramesExplainCaptureFailure() {
    RuntimeFixture fixture;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 14));

    QImage blackFrame(16, 12, QImage::Format_RGB32);
    blackFrame.fill(Qt::black);
    fixture.fake->emitFrame(blackFrame);
    fixture.fake->emitFrame(blackFrame);
    QVERIFY(fixture.runtime.diagnostic().isEmpty());
    fixture.fake->emitFrame(blackFrame);
    QVERIFY(fixture.runtime.diagnostic().contains(QStringLiteral("纯黑画面")));
    QVERIFY(fixture.runtime.hasFrame());

    QImage recoveredFrame(16, 12, QImage::Format_RGB32);
    recoveredFrame.fill(Qt::blue);
    fixture.fake->emitFrame(recoveredFrame);
    QVERIFY(fixture.runtime.diagnostic().isEmpty());
}

void AgentRemoteRuntimeTest::sessionProtocolIsStrictAndStateIsRemoteConfirmed() {
    AgentSessionConfigure configure;
    configure.mode = AgentSessionMode::StreamScale;
    configure.width = 1280;
    configure.height = 720;
    configure.dpiScale = 100;
    configure.maxFps = 60;
    configure.preferredCodecs = {QStringLiteral("h264"), QStringLiteral("jpeg")};
    const auto configureWire = AgentSessionProtocol::encode(configure);
    QVERIFY(configureWire.has_value());
    QVERIFY(AgentSessionProtocol::decode(*configureWire).has_value());
    QByteArray unknownVersion = *configureWire;
    unknownVersion.replace("\"version\":1", "\"version\":99");
    QVERIFY(!AgentSessionProtocol::decode(unknownVersion).has_value());

    RuntimeFixture fixture;
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controller, 30));
    QVERIFY(!fixture.runtime.sessionStateConfirmed());
    AgentSessionState rejected;
    rejected.requestedMode = AgentSessionMode::VirtualDisplay;
    rejected.status = QStringLiteral("rejected");
    rejected.errorCode = QStringLiteral("virtual-display-unavailable");
    rejected.desktopState = QStringLiteral("unknown");
    rejected.actualDisplayMode = AgentSessionMode::PhysicalMirror;
    rejected.actualDpiScale = 100;
    rejected.activeCodec = QStringLiteral("jpeg");
    rejected.captureBackend = QStringLiteral("qt-desktop-capture");
    const auto stateWire = AgentSessionProtocol::encode(rejected);
    QVERIFY(stateWire.has_value());
    QVERIFY(QMetaObject::invokeMethod(&fixture.transport, "controlMessage", Qt::DirectConnection,
                                      Q_ARG(QByteArray, *stateWire)));
    QVERIFY(fixture.runtime.sessionStateConfirmed());
    QCOMPARE(fixture.runtime.sessionConfigurationStatus(), QStringLiteral("rejected"));
    QCOMPARE(fixture.runtime.sessionErrorCode(), QStringLiteral("virtual-display-unavailable"));
    QCOMPARE(fixture.runtime.actualDisplayMode(), QStringLiteral("physical-mirror"));
    QCOMPARE(fixture.runtime.actualDesktopWidth(), 0);
    QCOMPARE(fixture.runtime.actualDesktopState(), QStringLiteral("unknown"));

    AgentHostCapabilities secureCapabilities;
    secureCapabilities.displayModes = {AgentSessionMode::PhysicalMirror};
    secureCapabilities.codecs = {QStringLiteral("h264")};
    secureCapabilities.maxFps = 60;
    secureCapabilities.secureDesktopCapability = true;
    const auto capabilitiesWire = AgentSessionProtocol::encode(secureCapabilities);
    QVERIFY(capabilitiesWire.has_value());
    QVERIFY(QMetaObject::invokeMethod(&fixture.transport, "controlMessage", Qt::DirectConnection,
                                      Q_ARG(QByteArray, *capabilitiesWire)));
    QVERIFY(fixture.runtime.secureDesktopAvailable());

    rejected.desktopState = QStringLiteral("locked");
    const auto lockedWire = AgentSessionProtocol::encode(rejected);
    QVERIFY(lockedWire.has_value());
    QVERIFY(QMetaObject::invokeMethod(&fixture.transport, "controlMessage", Qt::DirectConnection,
                                      Q_ARG(QByteArray, *lockedWire)));
    QCOMPARE(fixture.runtime.actualDesktopState(), QStringLiteral("locked"));
    QVERIFY(fixture.runtime.diagnostic().contains(QStringLiteral("可输入密码")));
    QVERIFY(fixture.runtime.sendPointerMove(10, 10));
    QCOMPARE(fixture.fake->pointerMoveCount, 1);
}

void AgentRemoteRuntimeTest::sessionProtocolRejectsMalformedAndUnsupportedModes() {
    const AgentHostCapabilities capabilities = AgentRemoteRuntime::localHostCapabilities();
    QCOMPARE(capabilities.displayModes, QList<AgentSessionMode>{AgentSessionMode::PhysicalMirror});
    QVERIFY(!capabilities.streamScale);
    QCOMPARE(AgentRemoteRuntime::sessionConfigurationError(AgentSessionMode::PhysicalMirror),
             QString{});
    QCOMPARE(AgentRemoteRuntime::sessionConfigurationError(AgentSessionMode::VirtualDisplay),
             QStringLiteral("virtual-display-unavailable"));
    QCOMPARE(AgentRemoteRuntime::sessionConfigurationError(AgentSessionMode::StreamScale),
             QStringLiteral("stream-scale-unavailable"));

    AgentSessionConfigure configure;
    configure.mode = AgentSessionMode::PhysicalMirror;
    configure.width = 1280;
    configure.height = 720;
    configure.dpiScale = 100;
    configure.maxFps = 60;
    configure.preferredCodecs = {QStringLiteral("h264")};
    const auto wire = AgentSessionProtocol::encode(configure);
    QVERIFY(wire.has_value());
    QByteArray unknownField = *wire;
    unknownField.replace("\"payload\":{", "\"payload\":{\"unknown\":true,");
    QVERIFY(!AgentSessionProtocol::decode(unknownField).has_value());
    QByteArray fractionalWidth = *wire;
    fractionalWidth.replace("\"width\":1280", "\"width\":1280.5");
    QVERIFY(!AgentSessionProtocol::decode(fractionalWidth).has_value());
    QVERIFY(!AgentSessionProtocol::decode(
                 QByteArray(AgentSessionProtocol::MaximumPayloadBytes + 1, 'x'))
                 .has_value());
}

void AgentRemoteRuntimeTest::controlledVirtualDisplayUsesRuntimeCapability() {
    RuntimeFixture fixture;
    fixture.fake->virtualAvailable = true;
    fixture.fake->reportedDesktopSize = QSize(2560, 1440);
    QVERIFY(fixture.runtime.handoff(&fixture.transport, AgentPeerRole::Controlled, 31));

    AgentSessionConfigure configure;
    configure.mode = AgentSessionMode::VirtualDisplay;
    configure.width = 2560;
    configure.height = 1440;
    configure.dpiScale = 125;
    configure.maxFps = 60;
    configure.preferredCodecs = {QStringLiteral("h264")};
    const auto wire = AgentSessionProtocol::encode(configure);
    QVERIFY(wire.has_value());
    QVERIFY(QMetaObject::invokeMethod(&fixture.transport, "controlMessage", Qt::DirectConnection,
                                      Q_ARG(QByteArray, *wire)));
    QCOMPARE(fixture.fake->displayModeSetCount, 1);
    QCOMPARE(fixture.fake->lastDisplayMode, AgentSessionMode::VirtualDisplay);
    QCOMPARE(fixture.fake->lastDisplayConfiguration.width, 2560);
    QCOMPARE(fixture.fake->lastDisplayConfiguration.height, 1440);
    QCOMPARE(fixture.fake->lastDisplayConfiguration.dpiScale, 125);
    QCOMPARE(fixture.fake->lastDisplayConfiguration.maxFps, 60);
    QCOMPARE(fixture.fake->currentDisplayMode, AgentSessionMode::VirtualDisplay);

    fixture.fake->displayModeSetResult = false;
    configure.mode = AgentSessionMode::PhysicalMirror;
    const auto rejectedWire = AgentSessionProtocol::encode(configure);
    QVERIFY(rejectedWire.has_value());
    QVERIFY(QMetaObject::invokeMethod(&fixture.transport, "controlMessage", Qt::DirectConnection,
                                      Q_ARG(QByteArray, *rejectedWire)));
    QCOMPARE(fixture.fake->displayModeSetCount, 2);
}

void AgentRemoteRuntimeTest::waylandHeadlessPolicySelectsVirtualSource() {
    using Policy = AgentWaylandHeadlessPolicy;
    QVERIFY(!Policy::shouldStartVirtual(true,
                                       Policy::MonitorSource | Policy::VirtualSource));
    QVERIFY(Policy::shouldStartVirtual(false,
                                      Policy::MonitorSource | Policy::VirtualSource));
    QVERIFY(!Policy::shouldStartVirtual(false, Policy::MonitorSource));
    QVERIFY(Policy::canFallbackToVirtual(true, true, Policy::VirtualSource));
    QVERIFY(!Policy::canFallbackToVirtual(false, true, Policy::VirtualSource));
    QVERIFY(!Policy::canFallbackToVirtual(true, false, Policy::VirtualSource));
    QVERIFY(!Policy::canFallbackToVirtual(true, true, Policy::MonitorSource));
}

QTEST_MAIN(AgentRemoteRuntimeTest)

#include "tst_agentremoteruntime.moc"
