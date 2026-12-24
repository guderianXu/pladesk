#include "agent/AgentGamepadProtocol.h"

#include <QtTest>

using namespace remote::agent;

class AgentGamepadProtocolTest final : public QObject {
    Q_OBJECT

  private slots:
    void stateRoundTrip();
    void feedbackRoundTrip();
    void rejectsMalformedAndStale();
    void slotsHaveIndependentOrdering();
};

void AgentGamepadProtocolTest::stateRoundTrip() {
    AgentGamepadMessage message;
    message.type = AgentGamepadMessageType::State;
    message.sequence = 42;
    message.slot = 2;
    message.state = {2, true, 0x8123, 17, 231, -32768, 32767, -1234, 5678};
    const auto wire = AgentGamepadProtocol::encode(message);
    QVERIFY(wire);
    QCOMPARE(wire->size(), static_cast<qsizetype>(AgentGamepadProtocol::WireSize));
    const auto decoded = AgentGamepadProtocol::decode(*wire);
    QVERIFY(decoded);
    QCOMPARE(decoded->sequence, 42U);
    QCOMPARE(decoded->state.slot, 2);
    QVERIFY(decoded->state.connected);
    QCOMPARE(decoded->state.buttons, 0x8123U);
    QCOMPARE(decoded->state.leftTrigger, 17);
    QCOMPARE(decoded->state.rightTrigger, 231);
    QCOMPARE(decoded->state.leftX, -32768);
    QCOMPARE(decoded->state.leftY, 32767);
    QCOMPARE(decoded->state.rightX, -1234);
    QCOMPARE(decoded->state.rightY, 5678);
}

void AgentGamepadProtocolTest::feedbackRoundTrip() {
    AgentGamepadMessage message;
    message.type = AgentGamepadMessageType::Feedback;
    message.sequence = 3;
    message.slot = 1;
    message.feedback = {1, 65535, 32768, 250};
    const auto decoded = AgentGamepadProtocol::decode(*AgentGamepadProtocol::encode(message));
    QVERIFY(decoded);
    QCOMPARE(decoded->feedback.lowFrequencyMotor, 65535);
    QCOMPARE(decoded->feedback.highFrequencyMotor, 32768);
    QCOMPARE(decoded->feedback.durationMilliseconds, 250);
}

void AgentGamepadProtocolTest::rejectsMalformedAndStale() {
    AgentGamepadMessage message;
    message.type = AgentGamepadMessageType::ReleaseAll;
    message.sequence = 2;
    message.slot = 0;
    auto wire = *AgentGamepadProtocol::encode(message);
    AgentGamepadReceiver receiver;
    QCOMPARE(receiver.ingest(wire, 1), AgentGamepadReceiveResult::Accepted);
    QCOMPARE(receiver.ingest(wire, 2), AgentGamepadReceiveResult::Duplicate);
    message.sequence = 1;
    QCOMPARE(receiver.ingest(*AgentGamepadProtocol::encode(message), 3),
             AgentGamepadReceiveResult::Stale);
    wire[7] = 1;
    QCOMPARE(receiver.ingest(wire, 4), AgentGamepadReceiveResult::Rejected);
}

void AgentGamepadProtocolTest::slotsHaveIndependentOrdering() {
    AgentGamepadReceiver receiver;
    for (std::uint8_t slot = 0; slot < AgentGamepadProtocol::MaximumSlots; ++slot) {
        AgentGamepadMessage message;
        message.type = AgentGamepadMessageType::ReleaseAll;
        message.sequence = 1;
        message.slot = slot;
        QCOMPARE(receiver.ingest(*AgentGamepadProtocol::encode(message), 10),
                 AgentGamepadReceiveResult::Accepted);
    }
}

QTEST_APPLESS_MAIN(AgentGamepadProtocolTest)
#include "tst_agentgamepadprotocol.moc"
