#include "agent/AgentSessionHandshake.h"

#include <QtTest>

class AgentSessionHandshakeTest : public QObject {
    Q_OBJECT

  private slots:
    void peersDeriveSameMediaKey();
    void tamperedAnswerIsRejectedAndConsumesPendingOffer();
    void tamperedTransportDescriptionsAreRejected();
    void malformedRemoteDescriptionDoesNotThrow();
};

void AgentSessionHandshakeTest::peersDeriveSameMediaKey() {
    auto controller = remote::agent::AgentSessionHandshake::generate();
    auto controlled = remote::agent::AgentSessionHandshake::generate();
    const std::string controllerId(32, '1');
    const std::string controlledId(32, '2');
    const std::string sessionId(32, '3');
    const auto offer = controller.begin(controllerId, controlledId, "v=0\r\na=offer\r\n");
    const auto privateKey = controller.exportIdentityPrivateKey();
    auto restored = remote::agent::AgentSessionHandshake::fromPrivateKey(privateKey);
    QCOMPARE(restored.identityPublicKey(), controller.identityPublicKey());
    const auto accepted = controlled.accept(sessionId, controllerId, controlledId,
                                            controller.identityPublicKey(), offer,
                                            "v=0\r\na=answer\r\n");
    QVERIFY(accepted.has_value());
    const auto controllerKey =
        controller.complete(sessionId, controlled.identityPublicKey(), accepted->answer);
    QVERIFY(controllerKey.has_value());
    QCOMPARE(*controllerKey, accepted->mediaKey);
}

void AgentSessionHandshakeTest::tamperedAnswerIsRejectedAndConsumesPendingOffer() {
    auto controller = remote::agent::AgentSessionHandshake::generate();
    auto controlled = remote::agent::AgentSessionHandshake::generate();
    const std::string controllerId(32, 'a');
    const std::string controlledId(32, 'b');
    const std::string sessionId(32, 'c');
    const auto offer = controller.begin(controllerId, controlledId, "v=0\r\na=offer\r\n");
    auto accepted = controlled.accept(sessionId, controllerId, controlledId,
                                      controller.identityPublicKey(), offer,
                                      "v=0\r\na=answer\r\n");
    QVERIFY(accepted.has_value());
    accepted->answer.signature.front() ^= 1;
    QVERIFY(!controller.complete(sessionId, controlled.identityPublicKey(), accepted->answer));
    accepted->answer.signature.front() ^= 1;
    QVERIFY(!controller.complete(sessionId, controlled.identityPublicKey(), accepted->answer));
}

void AgentSessionHandshakeTest::tamperedTransportDescriptionsAreRejected() {
    auto controller = remote::agent::AgentSessionHandshake::generate();
    auto controlled = remote::agent::AgentSessionHandshake::generate();
    const std::string controllerId(32, 'd');
    const std::string controlledId(32, 'e');
    const std::string sessionId(32, 'f');
    auto offer = controller.begin(controllerId, controlledId, "v=0\r\na=fingerprint:offer\r\n");
    auto tamperedOffer = offer;
    tamperedOffer.transportDescription += "a=modified\r\n";
    QVERIFY(!controlled.accept(sessionId, controllerId, controlledId,
                               controller.identityPublicKey(), tamperedOffer,
                               "v=0\r\na=fingerprint:answer\r\n"));

    auto accepted = controlled.accept(sessionId, controllerId, controlledId,
                                      controller.identityPublicKey(), offer,
                                      "v=0\r\na=fingerprint:answer\r\n");
    QVERIFY(accepted);
    accepted->answer.transportDescription += "a=modified\r\n";
    QVERIFY(!controller.complete(sessionId, controlled.identityPublicKey(), accepted->answer));
}

void AgentSessionHandshakeTest::malformedRemoteDescriptionDoesNotThrow() {
    auto controller = remote::agent::AgentSessionHandshake::generate();
    auto controlled = remote::agent::AgentSessionHandshake::generate();
    const std::string controllerId(32, '1');
    const std::string controlledId(32, '2');
    const std::string sessionId(32, '3');
    auto offer = controller.begin(controllerId, controlledId, "v=0\r\n");
    offer.transportType.clear();
    QVERIFY(!controlled.accept(sessionId, controllerId, controlledId,
                               controller.identityPublicKey(), offer, "v=0\r\n"));
}

QTEST_MAIN(AgentSessionHandshakeTest)
#include "tst_agentsessionhandshake.moc"
