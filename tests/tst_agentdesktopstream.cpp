#include "agent/AgentDesktopStream.h"
#include "agent/AgentTransport.h"

#include <QSemaphore>
#include <QSignalSpy>
#include <QtTest>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

using namespace remote::agent;

class TestCaptureSource final : public AgentScreenCaptureSource {
  public:
    bool application = true;
    bool guiThread = true;
    bool varyByCapture = false;
    bool unchanged = false;
    mutable int captures = 0;
    QImage image;

    [[nodiscard]] bool hasGuiApplication() const override {
        return application;
    }
    [[nodiscard]] bool isGuiThread() const override {
        return guiThread;
    }
    [[nodiscard]] QString platformName() const override {
        return QStringLiteral("xcb");
    }
    [[nodiscard]] int screenCount() const override {
        return 1;
    }
    [[nodiscard]] QScreen *screenAt(int index) const override {
        return index == 0 ? reinterpret_cast<QScreen *>(static_cast<quintptr>(1)) : nullptr;
    }
    [[nodiscard]] QPixmap grabDesktop(QScreen *) const override {
        ++captures;
        if (!varyByCapture)
            return QPixmap::fromImage(image);
        QImage next = image;
        next.fill(qRgb(captures & 255, 0, 0));
        return QPixmap::fromImage(next);
    }
    [[nodiscard]] bool lastCaptureUnchanged() const override {
        return unchanged;
    }
};

class FailingCodec final : public AgentDesktopStreamCodec {
  public:
    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::Jpeg, QStringLiteral("fake JPEG"), false,
                QStringLiteral("test encoder unavailable")};
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &, int) const override {
        return std::nullopt;
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        return std::nullopt;
    }
};

class MismatchedCodec final : public AgentDesktopStreamCodec {
  public:
    mutable std::atomic<int> decodeCalls = 0;

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::Jpeg, QStringLiteral("fake JPEG"), false,
                QStringLiteral("test decoder rejected frame")};
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &, int) const override {
        return std::nullopt;
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        ++decodeCalls;
        return QImage(3, 2, QImage::Format_RGBA8888);
    }
};

class BlockingCodec final : public AgentDesktopStreamCodec {
  public:
    mutable QSemaphore entered;
    mutable QSemaphore release;
    mutable QSemaphore completed;
    mutable std::mutex mutex;
    mutable std::vector<QImage> encodedImages;

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::Jpeg, QStringLiteral("blocking fake JPEG"), false, {}};
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &image,
                                                               int) const override {
        {
            std::lock_guard lock(mutex);
            encodedImages.push_back(image);
        }
        entered.release();
        release.acquire();
        completed.release();
        return AgentMediaEncodedFrame{
            AgentVideoCodec::Jpeg, static_cast<std::uint32_t>(image.width()),
            static_cast<std::uint32_t>(image.height()), QByteArrayLiteral("x")};
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        return std::nullopt;
    }
};

class CountingCodec final : public AgentDesktopStreamCodec {
  public:
    mutable std::atomic<int> encodeCalls = 0;

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::Jpeg, QStringLiteral("counting fake JPEG"), false, {}};
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &image,
                                                               int) const override {
        ++encodeCalls;
        return AgentMediaEncodedFrame{
            AgentVideoCodec::Jpeg, static_cast<std::uint32_t>(image.width()),
            static_cast<std::uint32_t>(image.height()), QByteArrayLiteral("encoded")};
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        return std::nullopt;
    }
};

class KeyFrameCodec final : public AgentDesktopStreamCodec {
  public:
    mutable std::atomic<int> keyFrameRequests = 0;

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::H264, QStringLiteral("keyframe fake H.264"), true, {}};
    }
    void requestKeyFrame() const override {
        ++keyFrameRequests;
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &, int) const override {
        return std::nullopt;
    }
    [[nodiscard]] AgentMediaEncodeResult encodeWithMetadata(const QImage &, int,
                                                            std::uint64_t,
                                                            std::uint64_t) const override {
        return {{}, true};
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        return std::nullopt;
    }
};

class PendingCodec final : public AgentDesktopStreamCodec {
  public:
    mutable std::atomic<int> encodeCalls = 0;

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::H264, QStringLiteral("async test hardware"), true, {}};
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &, int) const override {
        return std::nullopt;
    }
    [[nodiscard]] AgentMediaEncodeResult encodeWithMetadata(const QImage &, int, std::uint64_t,
                                                            std::uint64_t) const override {
        ++encodeCalls;
        return {{}, true};
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        return std::nullopt;
    }
};

class PendingDecodeCodec final : public AgentDesktopStreamCodec {
  public:
    mutable std::atomic<int> decodeCalls = 0;

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::H264, QStringLiteral("async test decoder"), false, {}};
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &, int) const override {
        return std::nullopt;
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        return std::nullopt;
    }
    [[nodiscard]] AgentMediaDecodeResult decodeResult(const AgentVideoFrame &) const override {
        ++decodeCalls;
        return {{}, true};
    }
};

class AgentDesktopStreamTest : public QObject {
    Q_OBJECT

  private slots:
    void localPeersTransmitH264RtpDesktopFrame();
    void reportsEncodeAndDecodeFailures();
    void retainsOnlyLatestRawFrameWhileEncoding();
    void suppressesCaptureWhileRawEncoderIsBusy();
    void stopSuppressesStaleWorkerCallbacks();
    void transportCloseCancelsActiveStream();
    void restartResetsReassemblyState();
    void defaultsToSixtyFramesPerSecondAndKeepsAdaptiveSteps();
    void adaptivePolicyReducesAndRestoresConfiguredQuality();
    void pendingHardwareEncodeDoesNotReportFailure();
    void pendingSoftwareDecodeDoesNotReportFailure();
    void skipsEncodingAndSendingUnchangedCapture();
    void rtpKeyFrameRequestReachesEncoder();
};

static void connectLocalPeers(AgentTransport &controller, AgentTransport &controlled) {
    QByteArray key(32, '\0');
    for (qsizetype index = 0; index < key.size(); ++index)
        key[index] = static_cast<char>(index + 1);
    QVERIFY(controller.setSessionKey(key));
    QVERIFY(controlled.setSessionKey(key));
    QObject::connect(&controller, &AgentTransport::localDescription, &controlled,
                     [&controlled](const QString &type, const QString &sdp) {
                         QVERIFY(controlled.setRemoteDescription(type, sdp));
                     });
    QObject::connect(&controlled, &AgentTransport::localDescription, &controller,
                     [&controller](const QString &type, const QString &sdp) {
                         QVERIFY(controller.setRemoteDescription(type, sdp));
                     });
    QObject::connect(&controller, &AgentTransport::localCandidate, &controlled,
                     [&controlled](const QString &candidate, const QString &mid) {
                         QVERIFY(controlled.addRemoteCandidate(candidate, mid));
                     });
    QObject::connect(&controlled, &AgentTransport::localCandidate, &controller,
                     [&controller](const QString &candidate, const QString &mid) {
                         QVERIFY(controller.addRemoteCandidate(candidate, mid));
                     });
    QVERIFY(controlled.start());
    QVERIFY(controller.start());
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), AgentTransport::State::Connected, 10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlled.state(), AgentTransport::State::Connected, 10'000);
}

static std::shared_ptr<const AgentScreenCapture> captureFor(const QImage &image) {
    auto source = std::make_shared<TestCaptureSource>();
    source->image = image;
    return std::make_shared<AgentScreenCapture>(source);
}

static QByteArray jpegBytes(const QImage &image) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "JPEG", 90))
        return {};
    return bytes;
}

void AgentDesktopStreamTest::localPeersTransmitH264RtpDesktopFrame() {
    QVERIFY(AgentTransport::available());
    QImage noisy(384, 384, QImage::Format_RGBA8888);
    for (int y = 0; y < noisy.height(); ++y) {
        auto *row = reinterpret_cast<QRgb *>(noisy.scanLine(y));
        for (int x = 0; x < noisy.width(); ++x)
            row[x] = qRgba((x * 17 + y * 31) & 255, (x * 73 + y * 11) & 255,
                           (x * 29 + y * 47) & 255, 255);
    }
    QVERIFY(jpegBytes(noisy).size() >
            static_cast<qsizetype>(AgentVideoProtocol::MaximumChunkBytes));

    AgentTransport controller(AgentPeerRole::Controller);
    AgentTransport controlled(AgentPeerRole::Controlled);
    connectLocalPeers(controller, controlled);
    AgentDesktopStream sender(captureFor(noisy));
    // This is a real H.264 RTP desktop-stream regression, not a JPEG or
    // DataChannel fallback test. A noisy all-intra source makes the emitted
    // hardware IDR large enough to exercise RTP packetization.
    QVERIFY(sender.setSettings({30, 75, 0}));
    QCOMPARE(sender.codecStatus().codec, AgentVideoCodec::H264);
    QVERIFY(sender.codecStatus().hardwareAccelerated);
    AgentDesktopStream receiver;
    QSignalSpy received(&receiver, &AgentDesktopStream::frameReceived);
    QSignalSpy rtpReceived(&controller, &AgentTransport::h264RtpPacketReceived);
    QSignalSpy fallbackVideo(&controller, &AgentTransport::videoMessage);
    QVERIFY(receiver.startReceiver(&controller));
    QVERIFY(sender.startSender(&controlled));
    QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, 10'000);
    QVERIFY(controlled.h264OutboundRtpPackets() > 0);
    QVERIFY(rtpReceived.size() > 0);
    QCOMPARE(fallbackVideo.size(), 0);
    const auto arguments = received.takeFirst();
    const QImage decoded = qvariant_cast<QImage>(arguments.at(0));
    QCOMPARE(decoded.size(), noisy.size());
    QCOMPARE(decoded.devicePixelRatio(), 1.0);
    QCOMPARE(decoded.format(), QImage::Format_RGBA8888);
    QCOMPARE(sender.telemetry().route, AgentDesktopStream::VideoRoute::Rtp);
    QCOMPARE(receiver.telemetry().route, AgentDesktopStream::VideoRoute::Rtp);
    QVERIFY(sender.telemetry().capturedFrames >= 1);
    QVERIFY(sender.telemetry().encodedFrames >= 1);
    QVERIFY(sender.telemetry().encodedFrameBytes > 0);
    QVERIFY(receiver.telemetry().receivedFrames >= 1);
    QVERIFY(receiver.telemetry().decodedFrames >= 1);
    sender.stop();
    receiver.stop();
    controller.close();
    controlled.close();
}

void AgentDesktopStreamTest::reportsEncodeAndDecodeFailures() {
    QImage image(16, 16, QImage::Format_RGB32);
    image.fill(Qt::blue);
    AgentTransport transport(AgentPeerRole::Controlled);
    AgentDesktopStream sender(captureFor(image), std::make_shared<FailingCodec>());
    QSignalSpy senderDiagnostics(&sender, &AgentDesktopStream::diagnostic);
    QVERIFY(sender.startSender(&transport));
    QTRY_COMPARE_WITH_TIMEOUT(senderDiagnostics.size(), 1, 2'000);
    QCOMPARE(senderDiagnostics.takeFirst().at(0).toString(),
             QStringLiteral("桌面编码失败（fake JPEG）：test encoder unavailable"));
    sender.stop();

    auto mismatch = std::make_shared<MismatchedCodec>();
    AgentDesktopStream receiver({}, mismatch);
    QSignalSpy receiverDiagnostics(&receiver, &AgentDesktopStream::diagnostic);
    AgentTransport receiverTransport(AgentPeerRole::Controller);
    QVERIFY(receiver.startReceiver(&receiverTransport));
    AgentVideoFrame frame;
    frame.frameId = 1;
    frame.captureTimestampMicros = 7;
    frame.width = 2;
    frame.height = 2;
    frame.encoded = QByteArrayLiteral("not-a-real-jpeg");
    AgentVideoFragmenter fragmenter;
    const auto fragments = fragmenter.fragment(frame);
    QVERIFY(fragments);
    for (const QByteArray &fragment : *fragments)
        receiverTransport.videoMessage(fragment);
    QTRY_COMPARE_WITH_TIMEOUT(receiverDiagnostics.size(), 1, 2'000);
    QTRY_COMPARE_WITH_TIMEOUT(mismatch->decodeCalls.load(), 1, 2'000);
    QCOMPARE(
        receiverDiagnostics.takeFirst().at(0).toString(),
        QStringLiteral("桌面解码失败（fake JPEG）：test decoder rejected frame"));
    receiver.stop();
}

void AgentDesktopStreamTest::retainsOnlyLatestRawFrameWhileEncoding() {
    auto source = std::make_shared<TestCaptureSource>();
    source->varyByCapture = true;
    source->image = QImage(8, 8, QImage::Format_RGB32);
    source->image.fill(Qt::green);
    auto codec = std::make_shared<BlockingCodec>();
    AgentTransport transport(AgentPeerRole::Controlled);
    AgentDesktopStream sender(std::make_shared<AgentScreenCapture>(source), codec);
    QVERIFY(sender.startSender(&transport));
    QTRY_VERIFY_WITH_TIMEOUT(codec->entered.available() >= 1, 2'000);
    QVERIFY(codec->entered.tryAcquire());
    QTRY_VERIFY_WITH_TIMEOUT(source->captures >= 2, 2'000);
    codec->release.release(2);
    QTRY_VERIFY_WITH_TIMEOUT(
        [&codec] {
            std::lock_guard lock(codec->mutex);
            return codec->encodedImages.size() >= 2;
        }(),
        2'000);
    {
        std::lock_guard lock(codec->mutex);
        QVERIFY(codec->encodedImages.size() <= 3);
        QCOMPARE(codec->encodedImages.at(0).pixelColor(0, 0), QColor(1, 0, 0));
        QVERIFY(codec->encodedImages.at(1).pixelColor(0, 0).red() >= 2);
    }
    const auto telemetry = sender.telemetry();
    QVERIFY(telemetry.capturedFrames >= 2);
    QVERIFY(telemetry.droppedBeforeEncode <= 1);
    QVERIFY(telemetry.encodedFrames >= 1);
    QVERIFY(telemetry.encodeDurationMicros > 0);
    codec->release.release(4);
    sender.stop();
    codec->release.release(4);
}

void AgentDesktopStreamTest::suppressesCaptureWhileRawEncoderIsBusy() {
    auto source = std::make_shared<TestCaptureSource>();
    source->varyByCapture = true;
    source->image = QImage(8, 8, QImage::Format_RGB32);
    source->image.fill(Qt::green);
    auto codec = std::make_shared<BlockingCodec>();
    AgentTransport transport(AgentPeerRole::Controlled);
    AgentDesktopStream sender(std::make_shared<AgentScreenCapture>(source), codec);
    QVERIFY(sender.startSender(&transport));

    QTRY_VERIFY_WITH_TIMEOUT(codec->entered.available() >= 1, 2'000);
    QVERIFY(codec->entered.tryAcquire());
    const int capturesWhenEncoderBlocked = source->captures;
    QTest::qWait(220);

    // Once the worker owns one raw frame and the codec is blocked, subsequent
    // timer ticks must not capture and copy frames that cannot be encoded yet.
    QVERIFY2(source->captures - capturesWhenEncoderBlocked <= 1,
             qPrintable(QStringLiteral("unexpected captures while blocked: %1")
                            .arg(source->captures - capturesWhenEncoderBlocked)));

    sender.stop();
    codec->release.release(2);
}

void AgentDesktopStreamTest::stopSuppressesStaleWorkerCallbacks() {
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    auto codec = std::make_shared<BlockingCodec>();
    AgentTransport transport(AgentPeerRole::Controlled);
    AgentDesktopStream sender(captureFor(image), codec);
    QSignalSpy diagnostics(&sender, &AgentDesktopStream::diagnostic);
    QVERIFY(sender.startSender(&transport));
    QTRY_VERIFY_WITH_TIMEOUT(codec->entered.available() >= 1, 2'000);
    QVERIFY(codec->entered.tryAcquire());
    sender.stop();
    codec->release.release();
    QTRY_VERIFY_WITH_TIMEOUT(codec->completed.available() >= 1, 2'000);
    QVERIFY(codec->completed.tryAcquire());
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCOMPARE(diagnostics.size(), 0);
}

void AgentDesktopStreamTest::transportCloseCancelsActiveStream() {
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::cyan);
    auto codec = std::make_shared<BlockingCodec>();
    AgentTransport transport(AgentPeerRole::Controlled);
    AgentDesktopStream sender(captureFor(image), codec);
    QSignalSpy diagnostics(&sender, &AgentDesktopStream::diagnostic);
    QVERIFY(sender.startSender(&transport));
    QTRY_VERIFY_WITH_TIMEOUT(codec->entered.available() >= 1, 2'000);
    QVERIFY(codec->entered.tryAcquire());
    transport.close();
    QVERIFY(!sender.isSending());
    codec->release.release();
    QTRY_VERIFY_WITH_TIMEOUT(codec->completed.available() >= 1, 2'000);
    QVERIFY(codec->completed.tryAcquire());
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCOMPARE(diagnostics.size(), 0);
}

void AgentDesktopStreamTest::restartResetsReassemblyState() {
    AgentTransport transport(AgentPeerRole::Controller);
    AgentDesktopStream receiver;
    QSignalSpy received(&receiver, &AgentDesktopStream::frameReceived);
    QImage image(9, 7, QImage::Format_RGB32);
    image.fill(Qt::yellow);
    AgentVideoFrame frame;
    frame.frameId = 1;
    frame.captureTimestampMicros = 42;
    frame.width = static_cast<std::uint32_t>(image.width());
    frame.height = static_cast<std::uint32_t>(image.height());
    frame.encoded = jpegBytes(image);
    AgentVideoFragmenter fragmenter;
    const auto fragments = fragmenter.fragment(frame);
    QVERIFY(fragments);
    QVERIFY(receiver.startReceiver(&transport));
    for (const QByteArray &fragment : *fragments)
        transport.videoMessage(fragment);
    QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, 2'000);
    QCOMPARE(receiver.telemetry().route, AgentDesktopStream::VideoRoute::DataChannel);
    QCOMPARE(receiver.telemetry().receivedFrames, std::uint64_t{1});
    QCOMPARE(receiver.telemetry().decodedFrames, std::uint64_t{1});
    receiver.stop();
    QVERIFY(receiver.startReceiver(&transport));
    QCOMPARE(receiver.telemetry().receivedFrames, std::uint64_t{0});
    QCOMPARE(receiver.telemetry().decodedFrames, std::uint64_t{0});
    QCOMPARE(receiver.telemetry().route, AgentDesktopStream::VideoRoute::Unknown);
    for (const QByteArray &fragment : *fragments)
        transport.videoMessage(fragment);
    QTRY_COMPARE_WITH_TIMEOUT(received.size(), 2, 2'000);
    receiver.stop();
}

void AgentDesktopStreamTest::defaultsToSixtyFramesPerSecondAndKeepsAdaptiveSteps() {
    AgentDesktopStream stream;
    QCOMPARE(stream.settings().framesPerSecond, 60);
    QVERIFY(stream.setSettings({60, 75, 0}));
    QVERIFY(!stream.setSettings({61, 75, 0}));

    const auto normal = AgentDesktopStream::adaptiveSettingsFor(stream.settings(), 0);
    const auto congested = AgentDesktopStream::adaptiveSettingsFor(stream.settings(), 3);
    QCOMPARE(normal.framesPerSecond, 60);
    QCOMPARE(congested.framesPerSecond, 30);
    QVERIFY(congested.framesPerSecond < normal.framesPerSecond);
}

void AgentDesktopStreamTest::adaptivePolicyReducesAndRestoresConfiguredQuality() {
    AgentDesktopStream::Settings settings;
    settings.framesPerSecond = 30;
    settings.jpegQuality = 85;
    const auto normal = AgentDesktopStream::adaptiveSettingsFor(settings, 0);
    const auto congested = AgentDesktopStream::adaptiveSettingsFor(settings, 3);
    QCOMPARE(normal.framesPerSecond, 30);
    QCOMPARE(normal.jpegQuality, 85);
    QCOMPARE(normal.scalePercent, 100);
    QCOMPARE(congested.framesPerSecond, 15);
    QCOMPARE(congested.jpegQuality, 70);
    QCOMPARE(congested.scalePercent, 85);
    QCOMPARE(AgentDesktopStream::adaptiveSettingsFor(settings, 1).scalePercent, 100);
    QCOMPARE(AgentDesktopStream::adaptiveSettingsFor(settings, 2).scalePercent, 100);
    QCOMPARE(AgentDesktopStream::adaptiveSettingsFor(settings, -1).scalePercent, 100);
}

void AgentDesktopStreamTest::pendingHardwareEncodeDoesNotReportFailure() {
    QImage image(16, 16, QImage::Format_RGBA8888);
    image.fill(Qt::black);
    auto codec = std::make_shared<PendingCodec>();
    AgentTransport transport(AgentPeerRole::Controlled);
    AgentDesktopStream sender(captureFor(image), codec);
    QSignalSpy diagnostics(&sender, &AgentDesktopStream::diagnostic);
    QVERIFY(sender.startSender(&transport));
    QTRY_VERIFY_WITH_TIMEOUT(codec->encodeCalls.load() > 0, 2'000);
    QCOMPARE(diagnostics.size(), 0);
    sender.stop();
}

void AgentDesktopStreamTest::pendingSoftwareDecodeDoesNotReportFailure() {
    auto codec = std::make_shared<PendingDecodeCodec>();
    AgentTransport transport(AgentPeerRole::Controller);
    AgentDesktopStream receiver({}, codec);
    QSignalSpy diagnostics(&receiver, &AgentDesktopStream::diagnostic);
    QVERIFY(receiver.startReceiver(&transport));
    AgentVideoFrame frame;
    frame.codec = AgentVideoCodec::H264;
    frame.frameId = 9;
    frame.captureTimestampMicros = 123;
    frame.width = 16;
    frame.height = 16;
    frame.encoded = QByteArray("\0\0\0\1\x65", 5);
    AgentVideoFragmenter fragmenter;
    const auto fragments = fragmenter.fragment(frame);
    QVERIFY(fragments);
    for (const QByteArray &fragment : *fragments)
        transport.videoMessage(fragment);
    QTRY_COMPARE_WITH_TIMEOUT(codec->decodeCalls.load(), 1, 2'000);
    QCOMPARE(diagnostics.size(), 0);
    receiver.stop();
}

void AgentDesktopStreamTest::skipsEncodingAndSendingUnchangedCapture() {
    auto source = std::make_shared<TestCaptureSource>();
    source->image = QImage(16, 16, QImage::Format_RGB32);
    source->image.fill(Qt::darkBlue);
    source->unchanged = true;
    auto codec = std::make_shared<CountingCodec>();
    AgentTransport controller(AgentPeerRole::Controller);
    AgentTransport controlled(AgentPeerRole::Controlled);
    connectLocalPeers(controller, controlled);
    QSignalSpy received(&controller, &AgentTransport::videoMessage);
    AgentDesktopStream sender(std::make_shared<AgentScreenCapture>(source), codec);
    QVERIFY(sender.startSender(&controlled));
    QTest::qWait(150);
    QCOMPARE(source->captures > 1, true);
    QCOMPARE(codec->encodeCalls.load(), 0);
    QCOMPARE(received.size(), 0);
    sender.stop();
    controller.close();
    controlled.close();
}

void AgentDesktopStreamTest::rtpKeyFrameRequestReachesEncoder() {
    if (!AgentTransport::mediaAvailable())
        QSKIP("libdatachannel media handlers are unavailable");
    QImage image(16, 16, QImage::Format_RGBA8888);
    image.fill(Qt::darkGreen);
    auto codec = std::make_shared<KeyFrameCodec>();
    AgentTransport transport(AgentPeerRole::Controlled);
    AgentDesktopStream sender(captureFor(image), codec);
    QVERIFY(sender.startSender(&transport));
    QVERIFY(QMetaObject::invokeMethod(&transport, "keyFrameRequested", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(codec->keyFrameRequests.load(), 1, 1'000);
    sender.stop();
}

QTEST_MAIN(AgentDesktopStreamTest)
#include "tst_agentdesktopstream.moc"
