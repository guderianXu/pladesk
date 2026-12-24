#include "agent/AgentTransport.h"
#include "agent/AgentSessionHandshake.h"

#include <QSignalSpy>
#include <QtTest>

#include <memory>

class AgentTransportTest : public QObject {
    Q_OBJECT

  private slots:
    void localPeersExchangeAuthenticatedMessages();
    void localPeersExchangeWholeVideoBatch();
    void backpressureDoesNotSpliceVideoBatches();
    void videoBatchLimitsAreBounded();
    void sessionKeyCanBeInstalledDuringNegotiation();
    void destructionDrainsQueuedTransportCallbacksSafely();
    void telemetryStartsWithHonestUnknownPath();
};

void AgentTransportTest::localPeersExchangeAuthenticatedMessages() {
    QByteArray mediaKey(32, '\0');
    for (qsizetype index = 0; index < mediaKey.size(); ++index)
        mediaKey[index] = static_cast<char>(index + 1);

    remote::agent::AgentTransport controller(remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentTransport controlled(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(remote::agent::AgentTransport::available());
    QVERIFY(controller.setSessionKey(mediaKey));
    QVERIFY(controlled.setSessionKey(mediaKey));

    connect(&controller, &remote::agent::AgentTransport::localDescription, &controlled,
            [&controlled](const QString &type, const QString &sdp) {
                QVERIFY(controlled.setRemoteDescription(type, sdp));
            });
    connect(&controlled, &remote::agent::AgentTransport::localDescription, &controller,
            [&controller](const QString &type, const QString &sdp) {
                QVERIFY(controller.setRemoteDescription(type, sdp));
            });
    connect(&controller, &remote::agent::AgentTransport::localCandidate, &controlled,
            [&controlled](const QString &candidate, const QString &mid) {
                QVERIFY(controlled.addRemoteCandidate(candidate, mid));
            });
    connect(&controlled, &remote::agent::AgentTransport::localCandidate, &controller,
            [&controller](const QString &candidate, const QString &mid) {
                QVERIFY(controller.addRemoteCandidate(candidate, mid));
            });

    QSignalSpy controllerErrors(&controller, &remote::agent::AgentTransport::errorOccurred);
    QSignalSpy controlledErrors(&controlled, &remote::agent::AgentTransport::errorOccurred);
    QSignalSpy controlledControl(&controlled, &remote::agent::AgentTransport::controlMessage);
    QSignalSpy controllerVideo(&controller, &remote::agent::AgentTransport::videoMessage);
    QSignalSpy controlledGamepad(&controlled, &remote::agent::AgentTransport::gamepadMessage);
    QSignalSpy controllerGamepad(&controller, &remote::agent::AgentTransport::gamepadMessage);
    QSignalSpy controlledClipboard(&controlled,
                                   &remote::agent::AgentTransport::clipboardMessage);
    QSignalSpy controllerClipboard(&controller,
                                   &remote::agent::AgentTransport::clipboardMessage);
    QSignalSpy controlledFile(&controlled, &remote::agent::AgentTransport::fileMessage);
    QSignalSpy controllerFile(&controller, &remote::agent::AgentTransport::fileMessage);
    QSignalSpy controllerAudio(&controller, &remote::agent::AgentTransport::audioMessage);

    QVERIFY(controlled.start());
    QVERIFY(controller.start());
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlled.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QVERIFY(remote::agent::AgentTransport::videoChannelUnordered());
    QCOMPARE(remote::agent::AgentTransport::videoMaxRetransmits(), 0U);
    QVERIFY(remote::agent::AgentTransport::gamepadChannelUnordered());
    QCOMPARE(remote::agent::AgentTransport::gamepadMaxRetransmits(), 0U);
    QVERIFY(remote::agent::AgentTransport::audioChannelUnordered());
    QCOMPARE(remote::agent::AgentTransport::audioMaxRetransmits(), 0U);

    QVERIFY(controller.sendControl(QByteArrayLiteral("mouse:100,200")));
    QVERIFY(!controller.sendVideo(QByteArrayLiteral("controller-must-not-send-video")));
    QVERIFY(controlled.sendVideo(QByteArray::fromHex("000102ff")));
    QVERIFY(controller.sendGamepad(0, QByteArrayLiteral("pad-state")));
    QVERIFY(controlled.sendGamepad(0, QByteArrayLiteral("rumble")));
    QVERIFY(controller.sendClipboardBatch({QByteArrayLiteral("clipboard-to-controlled")}));
    QVERIFY(controlled.sendClipboardBatch({QByteArrayLiteral("clipboard-to-controller")}));
    QVERIFY(controller.sendFileMessage(QByteArrayLiteral("file-to-controlled")));
    QVERIFY(controlled.sendFileMessage(QByteArrayLiteral("file-to-controller")));
    QVERIFY(!controller.sendAudio(QByteArrayLiteral("controller-must-not-send-audio")));
    QVERIFY(controlled.sendAudio(QByteArrayLiteral("opus-frame")));
    QTRY_COMPARE_WITH_TIMEOUT(controlledControl.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerVideo.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlledGamepad.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerGamepad.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlledClipboard.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerClipboard.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlledFile.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerFile.size(), 1, 5'000);
    QTRY_COMPARE_WITH_TIMEOUT(controllerAudio.size(), 1, 5'000);
    QCOMPARE(controlledControl.takeFirst().at(0).toByteArray(), QByteArrayLiteral("mouse:100,200"));
    QCOMPARE(controllerVideo.takeFirst().at(0).toByteArray(), QByteArray::fromHex("000102ff"));
    QCOMPARE(controlledGamepad.takeFirst().at(0).toByteArray(), QByteArrayLiteral("pad-state"));
    QCOMPARE(controllerGamepad.takeFirst().at(0).toByteArray(), QByteArrayLiteral("rumble"));
    QCOMPARE(controlledClipboard.takeFirst().at(0).toByteArray(),
             QByteArrayLiteral("clipboard-to-controlled"));
    QCOMPARE(controllerClipboard.takeFirst().at(0).toByteArray(),
             QByteArrayLiteral("clipboard-to-controller"));
    QCOMPARE(controlledFile.takeFirst().at(0).toByteArray(),
             QByteArrayLiteral("file-to-controlled"));
    QCOMPARE(controllerFile.takeFirst().at(0).toByteArray(),
             QByteArrayLiteral("file-to-controller"));
    QCOMPARE(controllerAudio.takeFirst().at(0).toByteArray(), QByteArrayLiteral("opus-frame"));
    QCOMPARE(controllerErrors.size(), 0);
    QCOMPARE(controlledErrors.size(), 0);
    const auto telemetry = controller.telemetry();
    QCOMPARE(telemetry.pathType, remote::agent::AgentTransport::PathType::P2P);
    QVERIFY(telemetry.videoBufferedBytes <= 2U * 1024U * 1024U);

    controller.close();
    controlled.close();
}

void AgentTransportTest::telemetryStartsWithHonestUnknownPath() {
    remote::agent::AgentTransport transport(remote::agent::AgentPeerRole::Controller);
    const auto telemetry = transport.telemetry();
    QCOMPARE(telemetry.pathType, remote::agent::AgentTransport::PathType::Unknown);
    QCOMPARE(telemetry.videoBufferedBytes, std::size_t{0});
    QCOMPARE(telemetry.droppedStaleFrames, std::uint64_t{0});
    QCOMPARE(telemetry.droppedCongestionFrames, std::uint64_t{0});
}

void AgentTransportTest::destructionDrainsQueuedTransportCallbacksSafely() {
    QVERIFY(remote::agent::AgentTransport::available());
    QByteArray mediaKey(32, '\0');
    for (qsizetype index = 0; index < mediaKey.size(); ++index)
        mediaKey[index] = static_cast<char>(index + 1);

    auto transport = std::make_unique<remote::agent::AgentTransport>(
        remote::agent::AgentPeerRole::Controller);
    QVERIFY(transport->setSessionKey(mediaKey));
    // setLocalDescription schedules the native local-description callback via
    // Impl::Dispatch. Delete before the owning Qt event loop processes it.
    QVERIFY(transport->start());
    transport.reset();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QVERIFY(true);
}

void AgentTransportTest::localPeersExchangeWholeVideoBatch() {
    QByteArray mediaKey(32, '\0');
    for (qsizetype index = 0; index < mediaKey.size(); ++index)
        mediaKey[index] = static_cast<char>(index + 1);
    remote::agent::AgentTransport controller(remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentTransport controlled(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(remote::agent::AgentTransport::available());
    QVERIFY(controller.setSessionKey(mediaKey));
    QVERIFY(controlled.setSessionKey(mediaKey));
    connect(&controller, &remote::agent::AgentTransport::localDescription, &controlled,
            [&controlled](const QString &type, const QString &sdp) {
                QVERIFY(controlled.setRemoteDescription(type, sdp));
            });
    connect(&controlled, &remote::agent::AgentTransport::localDescription, &controller,
            [&controller](const QString &type, const QString &sdp) {
                QVERIFY(controller.setRemoteDescription(type, sdp));
            });
    connect(&controller, &remote::agent::AgentTransport::localCandidate, &controlled,
            [&controlled](const QString &candidate, const QString &mid) {
                QVERIFY(controlled.addRemoteCandidate(candidate, mid));
            });
    connect(&controlled, &remote::agent::AgentTransport::localCandidate, &controller,
            [&controller](const QString &candidate, const QString &mid) {
                QVERIFY(controller.addRemoteCandidate(candidate, mid));
            });
    QSignalSpy video(&controller, &remote::agent::AgentTransport::videoMessage);
    QVERIFY(controlled.start());
    QVERIFY(controller.start());
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlled.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);

    QVERIFY(!controller.sendVideoBatch({}));
    const std::vector<QByteArray> batch{QByteArrayLiteral("frame-a"), QByteArrayLiteral("frame-b"),
                                        QByteArrayLiteral("frame-c")};
    QVERIFY(controlled.sendVideoBatch(batch));
    QTRY_COMPARE_WITH_TIMEOUT(video.size(), 3, 5'000);
    QCOMPARE(video.at(0).at(0).toByteArray(), batch.at(0));
    QCOMPARE(video.at(1).at(0).toByteArray(), batch.at(1));
    QCOMPARE(video.at(2).at(0).toByteArray(), batch.at(2));
    controller.close();
    controlled.close();
}

void AgentTransportTest::backpressureDoesNotSpliceVideoBatches() {
    QByteArray mediaKey(32, '\0');
    for (qsizetype index = 0; index < mediaKey.size(); ++index)
        mediaKey[index] = static_cast<char>(index + 1);
    remote::agent::AgentTransport controller(remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentTransport controlled(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(remote::agent::AgentTransport::available());
    QVERIFY(controller.setSessionKey(mediaKey));
    QVERIFY(controlled.setSessionKey(mediaKey));
    connect(&controller, &remote::agent::AgentTransport::localDescription, &controlled,
            [&controlled](const QString &type, const QString &sdp) {
                QVERIFY(controlled.setRemoteDescription(type, sdp));
            });
    connect(&controlled, &remote::agent::AgentTransport::localDescription, &controller,
            [&controller](const QString &type, const QString &sdp) {
                QVERIFY(controller.setRemoteDescription(type, sdp));
            });
    connect(&controller, &remote::agent::AgentTransport::localCandidate, &controlled,
            [&controlled](const QString &candidate, const QString &mid) {
                QVERIFY(controlled.addRemoteCandidate(candidate, mid));
            });
    connect(&controlled, &remote::agent::AgentTransport::localCandidate, &controller,
            [&controller](const QString &candidate, const QString &mid) {
                QVERIFY(controller.addRemoteCandidate(candidate, mid));
            });
    QSignalSpy video(&controller, &remote::agent::AgentTransport::videoMessage);
    QVERIFY(controlled.start());
    QVERIFY(controller.start());
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlled.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);

    std::vector<QByteArray> first;
    first.reserve(8);
    for (int index = 0; index < 8; ++index)
        first.emplace_back(512 * 1024, static_cast<char>('A' + index));
    const std::vector<QByteArray> latest{QByteArrayLiteral("latest-0"),
                                         QByteArrayLiteral("latest-1")};
    QVERIFY(controlled.sendVideoBatch(first));
    QVERIFY(controlled.sendVideoBatch(latest));
    QTRY_COMPARE_WITH_TIMEOUT(video.size(), 10, 20'000);
    for (int index = 0; index < 8; ++index)
        QCOMPARE(video.at(index).at(0).toByteArray(), first.at(static_cast<std::size_t>(index)));
    QCOMPARE(video.at(8).at(0).toByteArray(), latest.at(0));
    QCOMPARE(video.at(9).at(0).toByteArray(), latest.at(1));
    controller.close();
    controlled.close();
}

void AgentTransportTest::videoBatchLimitsAreBounded() {
    QByteArray mediaKey(32, '\0');
    remote::agent::AgentTransport transport(remote::agent::AgentPeerRole::Controlled);
    QVERIFY(transport.setSessionKey(mediaKey));

    std::vector<QByteArray> tooMany;
    tooMany.reserve(513);
    for (int index = 0; index < 513; ++index)
        tooMany.emplace_back(QByteArrayLiteral("fragment"));
    QVERIFY(!transport.sendVideoBatch(tooMany));
}

void AgentTransportTest::sessionKeyCanBeInstalledDuringNegotiation() {
    const std::string controllerId(32, 'a');
    const std::string controlledId(32, 'b');
    const std::string sessionId(32, 'c');
    auto controllerHandshake = remote::agent::AgentSessionHandshake::generate();
    auto controlledHandshake = remote::agent::AgentSessionHandshake::generate();
    remote::agent::AgentTransport controller(remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentTransport controlled(remote::agent::AgentPeerRole::Controlled);
    std::optional<remote::agent::SessionOffer> signedOffer;

    connect(&controller, &remote::agent::AgentTransport::localDescription, &controlled,
            [&](const QString &type, const QString &sdp) {
                signedOffer = controllerHandshake.begin(controllerId, controlledId,
                                                        sdp.toStdString());
                QCOMPARE(type, QStringLiteral("offer"));
                QVERIFY(controlled.setRemoteDescription(type, sdp));
            });
    connect(&controlled, &remote::agent::AgentTransport::localDescription, &controller,
            [&](const QString &type, const QString &sdp) {
                QVERIFY(signedOffer);
                const auto accepted = controlledHandshake.accept(
                    sessionId, controllerId, controlledId, controllerHandshake.identityPublicKey(),
                    *signedOffer, sdp.toStdString());
                QVERIFY(accepted);
                QVERIFY(controlled.setSessionKey(QByteArray(
                    reinterpret_cast<const char *>(accepted->mediaKey.data()),
                    static_cast<qsizetype>(accepted->mediaKey.size()))));
                const auto controllerKey = controllerHandshake.complete(
                    sessionId, controlledHandshake.identityPublicKey(), accepted->answer);
                QVERIFY(controllerKey);
                QVERIFY(controller.setSessionKey(QByteArray(
                    reinterpret_cast<const char *>(controllerKey->data()),
                    static_cast<qsizetype>(controllerKey->size()))));
                QCOMPARE(type, QStringLiteral("answer"));
                QVERIFY(controller.setRemoteDescription(type, sdp));
            });
    connect(&controller, &remote::agent::AgentTransport::localCandidate, &controlled,
            [&controlled](const QString &candidate, const QString &mid) {
                QVERIFY(controlled.addRemoteCandidate(candidate, mid));
            });
    connect(&controlled, &remote::agent::AgentTransport::localCandidate, &controller,
            [&controller](const QString &candidate, const QString &mid) {
                QVERIFY(controller.addRemoteCandidate(candidate, mid));
            });

    QSignalSpy received(&controlled, &remote::agent::AgentTransport::controlMessage);
    QVERIFY(controlled.start());
    QVERIFY(controller.start());
    QTRY_COMPARE_WITH_TIMEOUT(controller.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlled.state(), remote::agent::AgentTransport::State::Connected,
                              10'000);
    QVERIFY(controller.sendControl(QByteArrayLiteral("authenticated-after-answer")));
    QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, 5'000);
    QCOMPARE(received.takeFirst().at(0).toByteArray(),
             QByteArrayLiteral("authenticated-after-answer"));
}

QTEST_MAIN(AgentTransportTest)
#include "tst_agenttransport.moc"
