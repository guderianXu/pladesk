#include "agent/AgentMediaCodec.h"

#include <QtTest>

#include <array>
#include <deque>
#include <optional>
#include <vector>

using namespace remote::agent;

namespace {

class FakeCodec final : public AgentMediaCodec {
  public:
    explicit FakeCodec(const AgentVideoCodec selected, const bool failDecode = false)
        : m_status{selected, QStringLiteral("test-%1").arg(static_cast<int>(selected)), false, {}},
          m_failDecode(failDecode) {}

    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return m_status;
    }

    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &image,
                                                               int) const override {
        if (image.isNull())
            return std::nullopt;
        const QByteArray payload = m_status.codec == AgentVideoCodec::Jpeg
                                       ? QByteArrayLiteral("fake-jpeg")
                                       : QByteArray("\0\0\0\1\x65\x88", 6);
        return AgentMediaEncodedFrame{m_status.codec, static_cast<std::uint32_t>(image.width()),
                                      static_cast<std::uint32_t>(image.height()), payload};
    }

    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &frame) const override {
        if (m_failDecode || frame.codec != m_status.codec || frame.encoded.isEmpty())
            return std::nullopt;
        return QImage(static_cast<int>(frame.width), static_cast<int>(frame.height),
                      QImage::Format_RGBA8888);
    }

  private:
    AgentMediaCodecStatus m_status;
    bool m_failDecode = false;
};

class PendingMetadataCodec final : public AgentMediaCodec {
  public:
    [[nodiscard]] AgentMediaCodecStatus status() const override {
        return {AgentVideoCodec::H264, QStringLiteral("async test hardware"), true, {}};
    }
    [[nodiscard]] std::optional<AgentMediaEncodedFrame> encode(const QImage &, int) const override {
        return std::nullopt;
    }
    [[nodiscard]] AgentMediaEncodeResult
    encodeWithMetadata(const QImage &image, int, std::uint64_t frameId,
                       std::uint64_t captureTimestampMicros) const override {
        if (m_calls++ == 0)
            return {{}, true};
        return {{AgentMediaEncodedFrame{
                    AgentVideoCodec::H264, static_cast<std::uint32_t>(image.width()),
                    static_cast<std::uint32_t>(image.height()), QByteArray("\0\0\0\1\x65", 5),
                    frameId, captureTimestampMicros}},
                false};
    }
    [[nodiscard]] std::optional<QImage> decode(const AgentVideoFrame &) const override {
        return std::nullopt;
    }

  private:
    mutable int m_calls = 0;
};

class ScriptedCodecIo final {
  public:
    using Result = AgentMediaCodecStateMachine::IoResult;

    std::deque<Result> receiveResults;
    std::deque<Result> sendResults;
    std::vector<QByteArray> events;

    [[nodiscard]] Result receive() {
        events.push_back(QByteArrayLiteral("receive"));
        if (receiveResults.empty())
            return Result::Again;
        const Result result = receiveResults.front();
        receiveResults.pop_front();
        return result;
    }

    [[nodiscard]] Result send() {
        events.push_back(QByteArrayLiteral("send"));
        if (sendResults.empty())
            return Result::Failed;
        const Result result = sendResults.front();
        sendResults.pop_front();
        return result;
    }
};

} // namespace

class AgentMediaCodecTest final : public QObject {
    Q_OBJECT

  private slots:
    void jpegFallbackRoundTrip();
    void reportsUnavailableHardwareFallback();
    void optionalHardwareProbe();
    void persistentH264SessionDecodesAccessUnitSequence();
    void persistentHardwarePathPreservesFrameMetadata();
    void softwareDecoderDispatchesCodecIds();
    void fakeCodecPropagatesAllCodecIds();
    void malformedDecodeIsRejected();
    void lowLatencyH264RecoveryIntervalIsBounded();
    void pendingHardwareEncodeIsNotABackendFailure();
    void encoderSendEagainDrainsBeforeRetry();
    void encoderQueueFullDrainsThenDropsOldestAndContinues();
    void continuousSubmissionsRemainDrainable();
    void decoderSendEagainDrainsBeforeRetry();
    void codecOrDimensionsChangeRequireSessionRebuild();
    void h264BitrateScalesWithDesktopResolution();
};

void AgentMediaCodecTest::h264BitrateScalesWithDesktopResolution() {
    QCOMPARE(AgentMediaRatePolicy::h264BitRate(1280, 720), std::int64_t{4'000'000});
    QCOMPARE(AgentMediaRatePolicy::h264BitRate(1920, 1080), std::int64_t{6'220'800});
    QCOMPARE(AgentMediaRatePolicy::h264BitRate(2560, 1440), std::int64_t{11'059'200});
    QCOMPARE(AgentMediaRatePolicy::h264BitRate(3840, 2160), std::int64_t{20'000'000});
}

void AgentMediaCodecTest::jpegFallbackRoundTrip() {
    auto codec =
        createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::Jpeg, false, 90});
    const auto status = codec->status();
    QCOMPARE(status.codec, AgentVideoCodec::Jpeg);
    QVERIFY(!status.hardwareAccelerated);
    QVERIFY(status.backend.contains(QStringLiteral("JPEG"), Qt::CaseInsensitive));

    QImage source(32, 24, QImage::Format_RGBA8888);
    source.fill(qRgba(20, 40, 80, 255));
    const auto encoded = codec->encode(source, 90);
    QVERIFY(encoded.has_value());
    QCOMPARE(encoded->codec, AgentVideoCodec::Jpeg);
    QCOMPARE(encoded->width, 32U);
    QCOMPARE(encoded->height, 24U);
    QVERIFY(!encoded->encoded.isEmpty());

    AgentVideoFrame frame;
    frame.codec = encoded->codec;
    frame.width = encoded->width;
    frame.height = encoded->height;
    frame.encoded = encoded->encoded;
    const auto decoded = codec->decode(frame);
    QVERIFY(decoded.has_value());
    QCOMPARE(decoded->size(), source.size());
    QCOMPARE(decoded->format(), QImage::Format_RGBA8888);
    QCOMPARE(decoded->devicePixelRatio(), 1.0);
}

void AgentMediaCodecTest::reportsUnavailableHardwareFallback() {
    auto codec = createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::H264, true, 75});
    const auto status = codec->status();
    if (status.codec == AgentVideoCodec::Jpeg) {
        QVERIFY(!status.hardwareAccelerated);
        QVERIFY(!status.unavailabilityReason.isEmpty());
    } else {
        QCOMPARE(status.codec, AgentVideoCodec::H264);
        QVERIFY(status.hardwareAccelerated);
        QVERIFY(status.unavailabilityReason.isEmpty());
        QVERIFY(status.backend.contains(QStringLiteral("FFmpeg"), Qt::CaseInsensitive));
#if defined(Q_OS_WIN)
        QVERIFY(status.backend.contains(QStringLiteral("h264_mf"), Qt::CaseInsensitive) ||
                status.backend.contains(QStringLiteral("h264_nvenc"), Qt::CaseInsensitive) ||
                status.backend.contains(QStringLiteral("h264_qsv"), Qt::CaseInsensitive) ||
                status.backend.contains(QStringLiteral("h264_amf"), Qt::CaseInsensitive));
#endif
    }
    QImage image(128, 128, QImage::Format_RGB32);
    image.fill(Qt::black);
    const auto encoded = codec->encode(image, 75);
    QVERIFY(encoded.has_value());
    QCOMPARE(encoded->codec,
             status.hardwareAccelerated ? AgentVideoCodec::H264 : AgentVideoCodec::Jpeg);
    if (status.hardwareAccelerated && encoded->codec == AgentVideoCodec::Jpeg) {
        const auto fallbackStatus = codec->status();
        QCOMPARE(fallbackStatus.codec, AgentVideoCodec::Jpeg);
        QVERIFY(fallbackStatus.unavailabilityReason.contains(QStringLiteral("fallback"),
                                                             Qt::CaseInsensitive));
    } else if (status.hardwareAccelerated) {
        QCOMPARE(codec->status().codec, AgentVideoCodec::H264);
    }
}

void AgentMediaCodecTest::optionalHardwareProbe() {
    QImage image(128, 128, QImage::Format_RGBA8888);
    image.fill(Qt::black);
    for (const auto selected : {AgentVideoCodec::H264, AgentVideoCodec::Hevc}) {
        auto sender = createAgentMediaCodec(AgentMediaCodecPreferences{selected, true, 75});
        const auto status = sender->status();
        if (!status.hardwareAccelerated) {
            qInfo().noquote() << "codec" << static_cast<int>(selected)
                              << "fallback:" << status.unavailabilityReason;
            QVERIFY(!status.unavailabilityReason.isEmpty());
            continue;
        }
        QCOMPARE(status.codec, selected);
        const auto encoded = sender->encode(image, 75);
        QVERIFY(encoded.has_value());
        QCOMPARE(encoded->codec, selected);
        QVERIFY(encoded->encoded.size() >= 4);

        // Exercise the receiver-side software FFmpeg dispatcher rather than
        // decoding through the VAAPI sender object.
        auto receiver =
            createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::Jpeg, false, 75});
        QVERIFY(!receiver->status().hardwareAccelerated);
        AgentVideoFrame frame;
        frame.codec = encoded->codec;
        frame.width = encoded->width;
        frame.height = encoded->height;
        frame.encoded = encoded->encoded;
        const auto decoded = receiver->decode(frame);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->size(), image.size());
        QCOMPARE(decoded->format(), QImage::Format_RGBA8888);
    }
}

void AgentMediaCodecTest::persistentH264SessionDecodesAccessUnitSequence() {
    auto sender =
        createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::H264, true, 75});
    if (!sender->status().hardwareAccelerated) {
        qInfo().noquote() << "persistent H.264 session not exercised:"
                          << sender->status().unavailabilityReason;
        QVERIFY(!sender->status().unavailabilityReason.isEmpty());
        return;
    }
    auto receiver =
        createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::Jpeg, false, 75});
    for (int index = 0; index < 3; ++index) {
        QImage image(128, 128, QImage::Format_RGBA8888);
        image.fill(QColor::fromRgb(20 * index, 70, 120));
        const auto encoded = sender->encode(image, 75);
        QVERIFY(encoded.has_value());
        AgentVideoFrame frame;
        frame.codec = encoded->codec;
        frame.width = encoded->width;
        frame.height = encoded->height;
        frame.encoded = encoded->encoded;
        const auto decoded = receiver->decode(frame);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->size(), image.size());
    }
}

void AgentMediaCodecTest::persistentHardwarePathPreservesFrameMetadata() {
    auto sender =
        createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::H264, true, 75});
    if (!sender->status().hardwareAccelerated) {
        qInfo().noquote() << "persistent metadata path not exercised:"
                          << sender->status().unavailabilityReason;
        return;
    }

    auto receiver =
        createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::Jpeg, false, 75});
    std::vector<AgentMediaEncodedFrame> frames;
    for (std::uint64_t index = 0; index < 8; ++index) {
        QImage image(128, 128, index % 2 == 0 ? QImage::Format_ARGB32
                                              : QImage::Format_RGBA8888);
        image.fill(QColor::fromRgb(static_cast<int>(index * 20), 80, 140));
        AgentMediaEncodeResult result =
            sender->encodeWithMetadata(image, 75, 100 + index, 1'000 + index);
        QVERIFY(!result.failed());
        if (result.frame)
            frames.push_back(std::move(*result.frame));
    }
    QVERIFY(frames.size() >= 2);
    std::uint64_t previousFrameId = 0;
    for (const AgentMediaEncodedFrame &encoded : frames) {
        QCOMPARE(encoded.codec, AgentVideoCodec::H264);
        QVERIFY(encoded.frameId >= 100U && encoded.frameId < 108U);
        QCOMPARE(encoded.captureTimestampMicros, 900U + encoded.frameId);
        QVERIFY(encoded.frameId > previousFrameId);
        previousFrameId = encoded.frameId;

        AgentVideoFrame frame;
        frame.codec = encoded.codec;
        frame.frameId = encoded.frameId;
        frame.captureTimestampMicros = encoded.captureTimestampMicros;
        frame.width = encoded.width;
        frame.height = encoded.height;
        frame.encoded = encoded.encoded;
        const auto decoded = receiver->decode(frame);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->size(), QSize(128, 128));
    }
}

void AgentMediaCodecTest::softwareDecoderDispatchesCodecIds() {
    // A hardware probe is the deterministic source of complete Annex-B access
    // units on this host. If a platform has no encoder device, the test records
    // that explicit capability result instead of pretending a software sender
    // exists; optionalHardwareProbe covers the successful path above.
    auto receiver =
        createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::Jpeg, false, 75});
    QVERIFY(!receiver->status().hardwareAccelerated);
#ifdef REMOTE_HAS_FFMPEG_HWCODEC
    QImage image(128, 128, QImage::Format_RGBA8888);
    image.fill(Qt::black);
    for (const auto selected : {AgentVideoCodec::H264, AgentVideoCodec::Hevc}) {
        auto sender = createAgentMediaCodec(AgentMediaCodecPreferences{selected, true, 75});
        if (!sender->status().hardwareAccelerated) {
            qInfo().noquote() << "receiver dispatcher codec" << static_cast<int>(selected)
                              << "not exercised: " << sender->status().unavailabilityReason;
            QVERIFY(!sender->status().unavailabilityReason.isEmpty());
            continue;
        }
        const auto encoded = sender->encode(image, 75);
        QVERIFY(encoded.has_value());
        AgentVideoFrame frame;
        frame.codec = selected;
        frame.width = encoded->width;
        frame.height = encoded->height;
        frame.encoded = encoded->encoded;
        const auto decoded = receiver->decode(frame);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->size(), image.size());
    }
#else
    AgentVideoFrame frame;
    frame.codec = AgentVideoCodec::H264;
    frame.width = 128;
    frame.height = 128;
    frame.encoded = QByteArrayLiteral("\0\0\0\1\x65\x88");
    QVERIFY(!receiver->decode(frame).has_value());
    qInfo() << "FFmpeg unavailable: receiver is explicitly JPEG-only";
#endif
}

void AgentMediaCodecTest::fakeCodecPropagatesAllCodecIds() {
    QImage image(16, 12, QImage::Format_RGBA8888);
    image.fill(Qt::green);
    constexpr std::array codecs = {AgentVideoCodec::Jpeg, AgentVideoCodec::H264,
                                   AgentVideoCodec::Hevc};
    for (const auto selected : codecs) {
        FakeCodec codec(selected);
        QCOMPARE(codec.status().codec, selected);
        const auto encoded = codec.encode(image, 80);
        QVERIFY(encoded.has_value());
        QCOMPARE(encoded->codec, selected);
        QCOMPARE(encoded->width, 16U);
        QCOMPARE(encoded->height, 12U);
        AgentVideoFrame frame;
        frame.codec = encoded->codec;
        frame.width = encoded->width;
        frame.height = encoded->height;
        frame.encoded = encoded->encoded;
        const auto decoded = codec.decode(frame);
        QVERIFY(decoded.has_value());
        QCOMPARE(decoded->size(), image.size());
    }
}

void AgentMediaCodecTest::malformedDecodeIsRejected() {
    FakeCodec codec(AgentVideoCodec::H264, true);
    AgentVideoFrame frame;
    frame.codec = AgentVideoCodec::H264;
    frame.width = 16;
    frame.height = 12;
    frame.encoded = QByteArray("\0\0\0\1\x65", 5);
    QVERIFY(!codec.decode(frame).has_value());

    auto jpeg = createAgentMediaCodec(AgentMediaCodecPreferences{AgentVideoCodec::Jpeg, false, 75});
    frame.codec = AgentVideoCodec::Jpeg;
    frame.encoded = QByteArrayLiteral("malformed");
    QVERIFY(!jpeg->decode(frame).has_value());
}

void AgentMediaCodecTest::lowLatencyH264RecoveryIntervalIsBounded() {
    QCOMPARE(AgentMediaCodec::LowLatencyH264KeyframeInterval, 30);
    QVERIFY(AgentMediaCodec::LowLatencyH264KeyframeInterval > 0);
    QVERIFY(AgentMediaCodec::LowLatencyH264KeyframeInterval <= 60);
}

void AgentMediaCodecTest::pendingHardwareEncodeIsNotABackendFailure() {
    PendingMetadataCodec codec;
    QImage image(16, 12, QImage::Format_RGBA8888);
    const auto pending = codec.encodeWithMetadata(image, 75, 41, 99);
    QVERIFY(pending.pending);
    QVERIFY(!pending.frame);
    QVERIFY(!pending.failed());
    QVERIFY(codec.status().unavailabilityReason.isEmpty());

    const auto ready = codec.encodeWithMetadata(image, 75, 42, 100);
    QVERIFY(ready.frame);
    QVERIFY(!ready.pending);
    QCOMPARE(ready.frame->frameId, 42U);
    QCOMPARE(ready.frame->captureTimestampMicros, 100U);
}

void AgentMediaCodecTest::encoderSendEagainDrainsBeforeRetry() {
    ScriptedCodecIo io;
    io.receiveResults = {ScriptedCodecIo::Result::Ok, ScriptedCodecIo::Result::Again,
                         ScriptedCodecIo::Result::Again};
    io.sendResults = {ScriptedCodecIo::Result::Again, ScriptedCodecIo::Result::Ok};

    QCOMPARE(AgentMediaCodecStateMachine::submit([&io] { return io.receive(); },
                                                 [&io] { return io.send(); }),
             AgentMediaCodecStateMachine::SubmitResult::Submitted);
    const std::vector<QByteArray> expected = {
        QByteArrayLiteral("receive"), QByteArrayLiteral("receive"), QByteArrayLiteral("send"),
        QByteArrayLiteral("receive"), QByteArrayLiteral("send")};
    QCOMPARE(io.events, expected);
}

void AgentMediaCodecTest::encoderQueueFullDrainsThenDropsOldestAndContinues() {
    QCOMPARE(AgentMediaCodecStateMachine::MaximumPendingFrames, std::size_t{2});
    QVERIFY(AgentMediaCodecStateMachine::canAcceptFrame(0));
    QVERIFY(AgentMediaCodecStateMachine::canAcceptFrame(1));
    QVERIFY(!AgentMediaCodecStateMachine::canAcceptFrame(2));
    ScriptedCodecIo io;
    io.receiveResults = {ScriptedCodecIo::Result::Again};
    io.sendResults = {ScriptedCodecIo::Result::Ok};
    std::size_t pending = AgentMediaCodecStateMachine::MaximumPendingFrames;
    int dropped = 0;

    QCOMPARE(AgentMediaCodecStateMachine::drain([&io] { return io.receive(); }),
             AgentMediaCodecStateMachine::IoResult::Again);
    QVERIFY(AgentMediaCodecStateMachine::discardOldestUntilBounded(
        [&pending] { return pending; },
        [&] {
            io.events.push_back(QByteArrayLiteral("drop"));
            --pending;
            ++dropped;
        }));
    QCOMPARE(AgentMediaCodecStateMachine::submit([&io] { return io.receive(); },
                                                 [&io] { return io.send(); }),
             AgentMediaCodecStateMachine::SubmitResult::Submitted);
    QCOMPARE(dropped, 1);
    QCOMPARE(pending, AgentMediaCodecStateMachine::MaximumPendingFrames - 1);
    const std::vector<QByteArray> expected = {
        QByteArrayLiteral("receive"), QByteArrayLiteral("drop"), QByteArrayLiteral("receive"),
        QByteArrayLiteral("send")};
    QCOMPARE(io.events, expected);
}

void AgentMediaCodecTest::continuousSubmissionsRemainDrainable() {
    ScriptedCodecIo io;
    io.receiveResults = {ScriptedCodecIo::Result::Again, ScriptedCodecIo::Result::Again,
                         ScriptedCodecIo::Result::Again};
    io.sendResults = {ScriptedCodecIo::Result::Ok, ScriptedCodecIo::Result::Ok,
                      ScriptedCodecIo::Result::Ok};

    for (int index = 0; index < 3; ++index)
        QCOMPARE(AgentMediaCodecStateMachine::submit([&io] { return io.receive(); },
                                                     [&io] { return io.send(); }),
                 AgentMediaCodecStateMachine::SubmitResult::Submitted);
    const std::vector<QByteArray> expected = {
        QByteArrayLiteral("receive"), QByteArrayLiteral("send"),    QByteArrayLiteral("receive"),
        QByteArrayLiteral("send"),    QByteArrayLiteral("receive"), QByteArrayLiteral("send")};
    QCOMPARE(io.events, expected);
}

void AgentMediaCodecTest::decoderSendEagainDrainsBeforeRetry() {
    ScriptedCodecIo io;
    io.receiveResults = {ScriptedCodecIo::Result::Ok, ScriptedCodecIo::Result::Ok,
                         ScriptedCodecIo::Result::Again, ScriptedCodecIo::Result::Again};
    io.sendResults = {ScriptedCodecIo::Result::Again, ScriptedCodecIo::Result::Ok};

    QCOMPARE(AgentMediaCodecStateMachine::submit([&io] { return io.receive(); },
                                                 [&io] { return io.send(); }),
             AgentMediaCodecStateMachine::SubmitResult::Submitted);
    const std::vector<QByteArray> expected = {
        QByteArrayLiteral("receive"), QByteArrayLiteral("receive"), QByteArrayLiteral("receive"),
        QByteArrayLiteral("send"),    QByteArrayLiteral("receive"), QByteArrayLiteral("send")};
    QCOMPARE(io.events, expected);
}

void AgentMediaCodecTest::codecOrDimensionsChangeRequireSessionRebuild() {
    QVERIFY(!AgentMediaCodecStateMachine::sessionRequiresRebuild(AgentVideoCodec::H264, 128, 72,
                                                                 AgentVideoCodec::H264, 128, 72));
    QVERIFY(AgentMediaCodecStateMachine::sessionRequiresRebuild(AgentVideoCodec::H264, 128, 72,
                                                                AgentVideoCodec::Hevc, 128, 72));
    QVERIFY(AgentMediaCodecStateMachine::sessionRequiresRebuild(AgentVideoCodec::H264, 128, 72,
                                                                AgentVideoCodec::H264, 192, 72));
    QVERIFY(AgentMediaCodecStateMachine::sessionRequiresRebuild(AgentVideoCodec::H264, 128, 72,
                                                                AgentVideoCodec::H264, 128, 108));
}

QTEST_MAIN(AgentMediaCodecTest)
#include "tst_agentmediacodec.moc"
