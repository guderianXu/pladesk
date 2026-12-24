#include "agent/AgentRtpVideoTransport.h"

#include <QtTest>

class AgentRtpVideoTransportTest : public QObject {
    Q_OBJECT

  private slots:
    void unavailableMediaUsesExistingDataChannelFallback();
    void rejectsInvalidAccessUnitsWithoutFallback();
    void rejectedFallbackDoesNotAccumulateForLaterFrames();
    void producesMonotonic90kHzTimestamps();
    void wraps90kHzTimestampWithoutSaturation();
};

void AgentRtpVideoTransportTest::unavailableMediaUsesExistingDataChannelFallback() {
    remote::agent::AgentTransport fallback(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(fallback.setSessionKey(QByteArray(32, '\x01')));
    remote::agent::AgentRtpVideoTransport transport(fallback);

    const auto submission = transport.sendH264AccessUnit(
        QByteArray::fromHex("00000001658884"), {QByteArrayLiteral("legacy-video-fragment")});
    QCOMPARE(submission.route, remote::agent::AgentRtpVideoTransport::Route::DataChannel);
#ifdef REMOTE_HAS_LIBDATACHANNEL_MEDIA
    QCOMPARE(submission.reason, remote::agent::AgentRtpVideoTransport::Reason::TrackUnavailable);
#else
    QCOMPARE(submission.reason, remote::agent::AgentRtpVideoTransport::Reason::MediaUnavailable);
#endif
}

void AgentRtpVideoTransportTest::rejectsInvalidAccessUnitsWithoutFallback() {
    remote::agent::AgentTransport fallback(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(fallback.setSessionKey(QByteArray(32, '\x02')));
    remote::agent::AgentRtpVideoTransport transport(fallback);

    const auto empty = transport.sendH264AccessUnit({}, {QByteArrayLiteral("fallback")});
    QCOMPARE(empty.route, remote::agent::AgentRtpVideoTransport::Route::Rejected);
    QCOMPARE(empty.reason, remote::agent::AgentRtpVideoTransport::Reason::InvalidAccessUnit);

    const auto oversized = transport.sendH264AccessUnit(
        QByteArray(static_cast<qsizetype>(
                       remote::agent::AgentRtpVideoTransport::MaximumAccessUnitBytes + 1U),
                   '\0'),
        {QByteArrayLiteral("fallback")});
    QCOMPARE(oversized.route, remote::agent::AgentRtpVideoTransport::Route::Rejected);
    QCOMPARE(oversized.reason, remote::agent::AgentRtpVideoTransport::Reason::InvalidAccessUnit);
}

void AgentRtpVideoTransportTest::rejectedFallbackDoesNotAccumulateForLaterFrames() {
    remote::agent::AgentTransport fallback(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(fallback.setSessionKey(QByteArray(32, '\x04')));
    remote::agent::AgentRtpVideoTransport transport(fallback);

    std::vector<QByteArray> tooManyFragments(513, QByteArrayLiteral("fragment"));
    const auto rejected = transport.sendH264AccessUnit(QByteArrayLiteral("h264-a"), tooManyFragments);
    QCOMPARE(rejected.route, remote::agent::AgentRtpVideoTransport::Route::Rejected);
    QCOMPARE(rejected.reason, remote::agent::AgentRtpVideoTransport::Reason::DataChannelRejected);

    const auto next = transport.sendH264AccessUnit(QByteArrayLiteral("h264-b"),
                                                   {QByteArrayLiteral("fresh-frame")});
    QCOMPARE(next.route, remote::agent::AgentRtpVideoTransport::Route::DataChannel);
}

void AgentRtpVideoTransportTest::producesMonotonic90kHzTimestamps() {
    remote::agent::AgentTransport fallback(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(fallback.setSessionKey(QByteArray(32, '\x03')));
    remote::agent::AgentRtpVideoTransport transport(fallback);
    const std::vector<QByteArray> fallbackPayloads{QByteArrayLiteral("legacy")};

    const auto first = transport.sendH264AccessUnit(QByteArrayLiteral("h264-a"), fallbackPayloads);
    const auto second = transport.sendH264AccessUnit(QByteArrayLiteral("h264-b"), fallbackPayloads);
    QCOMPARE(first.route, remote::agent::AgentRtpVideoTransport::Route::DataChannel);
    QCOMPARE(second.route, remote::agent::AgentRtpVideoTransport::Route::DataChannel);
    QVERIFY(second.rtpTimestamp > first.rtpTimestamp);
}

void AgentRtpVideoTransportTest::wraps90kHzTimestampWithoutSaturation() {
    remote::agent::AgentTransport fallback(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(fallback.setSessionKey(QByteArray(32, '\x05')));
    std::chrono::steady_clock::time_point now;
    remote::agent::AgentRtpVideoTransport transport(fallback, [&now] { return now; });
    const std::vector<QByteArray> fallbackPayloads{QByteArrayLiteral("legacy")};

    // (2^32 - 4) is divisible by nine, therefore its 90 kHz duration is an
    // exact integer number of nanoseconds and the regression is deterministic.
    constexpr std::uint64_t ticksBeforeWrap = (std::uint64_t{1} << 32U) - 4U;
    now += std::chrono::nanoseconds(ticksBeforeWrap * 100'000U / 9U);
    const auto beforeWrap = transport.sendH264AccessUnit(QByteArrayLiteral("h264-a"),
                                                         fallbackPayloads);
    const auto equalInstant = transport.sendH264AccessUnit(QByteArrayLiteral("h264-b"),
                                                           fallbackPayloads);
    now += std::chrono::nanoseconds(100'000U);
    const auto afterWrap = transport.sendH264AccessUnit(QByteArrayLiteral("h264-c"),
                                                        fallbackPayloads);

    QCOMPARE(beforeWrap.rtpTimestamp, std::uint32_t{0xfffffffcU});
    QCOMPARE(equalInstant.rtpTimestamp, std::uint32_t{0xfffffffdU});
    QCOMPARE(afterWrap.rtpTimestamp, std::uint32_t{5U});
}

QTEST_MAIN(AgentRtpVideoTransportTest)
#include "tst_agentrtpvideotransport.moc"
