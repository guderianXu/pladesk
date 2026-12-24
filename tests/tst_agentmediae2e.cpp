#include "agent/AgentRtpVideoTransport.h"

#include <QSignalSpy>
#include <QtTest>

#include <rtc/track.hpp>

class AgentMediaE2eTest : public QObject {
    Q_OBJECT

  private slots:
    void controlledSendsAnnexBTrackOnly();
};

namespace {

QByteArray sessionKey() {
    QByteArray key(32, '\0');
    for (qsizetype index = 0; index < key.size(); ++index)
        key[index] = static_cast<char>(index + 1);
    return key;
}

void wire(remote::agent::AgentTransport &left, remote::agent::AgentTransport &right) {
    QObject::connect(&left, &remote::agent::AgentTransport::localDescription, &right,
                     [&right](const QString &type, const QString &sdp) {
                         QVERIFY(right.setRemoteDescription(type, sdp));
                     });
    QObject::connect(&left, &remote::agent::AgentTransport::localCandidate, &right,
                     [&right](const QString &candidate, const QString &mid) {
                         QVERIFY(right.addRemoteCandidate(candidate, mid));
                     });
}

} // namespace

void AgentMediaE2eTest::controlledSendsAnnexBTrackOnly() {
    QVERIFY(remote::agent::AgentTransport::available());
    QVERIFY(remote::agent::AgentTransport::mediaAvailable());

    remote::agent::AgentTransport controller(remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentTransport controlled(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(controller.setSessionKey(sessionKey()));
    QVERIFY(controlled.setSessionKey(sessionKey()));
    wire(controller, controlled);
    wire(controlled, controller);

    QSignalSpy controllerTrack(&controller, &remote::agent::AgentTransport::h264TrackAvailable);
    QSignalSpy controlledTrack(&controlled, &remote::agent::AgentTransport::h264TrackAvailable);
    QSignalSpy controlledDescription(&controlled,
                                    &remote::agent::AgentTransport::localDescription);
    QSignalSpy controlledNack(&controlled,
                              &remote::agent::AgentTransport::h264NackResponderAvailable);
    QSignalSpy controlledPli(&controlled, &remote::agent::AgentTransport::keyFrameRequested);
    QSignalSpy controllerAccessUnit(&controller, &remote::agent::AgentTransport::h264AccessUnit);
    QSignalSpy controllerRtpPacket(&controller,
                                   &remote::agent::AgentTransport::h264RtpPacketReceived);
    QSignalSpy controllerSrtpPacket(&controller,
                                    &remote::agent::AgentTransport::h264SrtpPacketReceived);
    QSignalSpy controllerLegacyVideo(&controller, &remote::agent::AgentTransport::videoMessage);
    QSignalSpy controllerErrors(&controller, &remote::agent::AgentTransport::errorOccurred);
    QSignalSpy controlledErrors(&controlled, &remote::agent::AgentTransport::errorOccurred);

    QVERIFY(controlled.start());
    QVERIFY(controller.start());
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlled.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerTrack.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlledTrack.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlledDescription.size(), 1, 5'000);
    QVERIFY(controlledDescription.first().at(1).toString().contains(
        QStringLiteral("a=ssrc:1380799537")));
    QVERIFY(controller.h264Track());
    QVERIFY(controlled.h264Track());
    QCOMPARE(controller.h264Track()->direction(), rtc::Description::Direction::RecvOnly);
    QCOMPARE(controlled.h264Track()->direction(), rtc::Description::Direction::SendOnly);
    QTRY_COMPARE_WITH_TIMEOUT(controlledNack.size(), 1, 5'000);

    remote::agent::AgentRtpVideoTransport sender(controlled);
    QVERIFY(sender.attachTrack(controlled.h264Track()));
    const QByteArray accessUnit = QByteArray::fromHex("00000001658884");
    const auto sent = sender.sendH264AccessUnit(accessUnit, {QByteArrayLiteral("must-not-send")});
    QCOMPARE(sent.route, remote::agent::AgentRtpVideoTransport::Route::Rtp);
    QCOMPARE(sent.reason, remote::agent::AgentRtpVideoTransport::Reason::None);
    QVERIFY(controlled.h264OutboundRtpPackets() > 0);
    QTRY_COMPARE_WITH_TIMEOUT(controllerSrtpPacket.size(), 1, 10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerRtpPacket.size(), 1, 10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerAccessUnit.size(), 1, 10'000);
    QCOMPARE(controllerAccessUnit.takeFirst().at(0).toByteArray(), accessUnit);
    QCOMPARE(controllerLegacyVideo.size(), 0);
    QVERIFY(controller.h264Track()->requestKeyframe());
    QTRY_COMPARE_WITH_TIMEOUT(controlledPli.size(), 1, 5'000);
    QCOMPARE(controllerErrors.size(), 0);
    QCOMPARE(controlledErrors.size(), 0);

    controller.close();
    controlled.close();
}

QTEST_MAIN(AgentMediaE2eTest)
#include "tst_agentmediae2e.moc"
