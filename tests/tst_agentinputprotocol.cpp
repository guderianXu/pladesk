#include "agent/AgentInputProtocol.h"

#include <QtTest>

using namespace remote::agent;

class AgentInputProtocolTest final : public QObject {
    Q_OBJECT
  private slots:
    void roundTripsAllTypes();
    void rejectsMalformedOversizeAndInvalidText();
    void rejectsStaleDuplicateAndRateFloods();
    void preservesCoordinateExtremes();
};

namespace {
AgentInputMessage message(const AgentInputType type, const std::uint64_t sequence) {
    AgentInputMessage result;
    result.type = type;
    result.sequence = sequence;
    result.pointerMove = {0, 65535};
    result.pointerButton = {AgentPointerButton::Secondary, AgentButtonAction::Press, 0x04,
                             65535, 0};
    result.wheel = {-2, 3, 1, 65534};
    result.key = {0x04, AgentModifierLeftShift, AgentKeyAction::Repeat};
    result.text.utf8 = QString::fromUtf8("Gr\xC3\xBC\xC3\x9F\xE9\x87\x8C").toUtf8();
    return result;
}
QByteArray encoded(const AgentInputMessage &value) {
    const auto wire = AgentInputProtocol::encode(value);
    Q_ASSERT(wire.has_value());
    return *wire;
}
} // namespace

void AgentInputProtocolTest::roundTripsAllTypes() {
    for (const auto type : {AgentInputType::PointerMove, AgentInputType::PointerButton,
                            AgentInputType::Wheel, AgentInputType::Key, AgentInputType::Text,
                            AgentInputType::ReleaseAll}) {
        const auto source = message(type, static_cast<std::uint64_t>(type));
        const auto parsed = AgentInputProtocol::decode(encoded(source));
        QVERIFY(parsed.has_value());
        QCOMPARE(parsed->type, source.type);
        QCOMPARE(parsed->sequence, source.sequence);
        if (type == AgentInputType::Text)
            QCOMPARE(parsed->text.utf8, source.text.utf8);
    }
}

void AgentInputProtocolTest::rejectsMalformedOversizeAndInvalidText() {
    auto wire = encoded(message(AgentInputType::Key, 1));
    wire[0] = 'x';
    QVERIFY(!AgentInputProtocol::decode(wire));
    wire = encoded(message(AgentInputType::Key, 1));
    wire[28] = 1; // reserved header field
    QVERIFY(!AgentInputProtocol::decode(wire));
    wire = encoded(message(AgentInputType::Key, 1));
    wire[5] = static_cast<char>(127); // unknown type
    QVERIFY(!AgentInputProtocol::decode(wire));
    QVERIFY(!AgentInputProtocol::decode(QByteArray(AgentInputProtocol::MaximumMessageBytes + 1,
                                                   'x')));
    auto invalid = message(AgentInputType::Text, 2);
    invalid.text.utf8 = QByteArray("a\0b", 3);
    QVERIFY(!AgentInputProtocol::encode(invalid));
    invalid.text.utf8 = QByteArray("\xc0\xaf", 2);
    QVERIFY(!AgentInputProtocol::encode(invalid));
}

void AgentInputProtocolTest::rejectsStaleDuplicateAndRateFloods() {
    AgentInputReceiver receiver;
    const auto first = encoded(message(AgentInputType::PointerMove, 2));
    QCOMPARE(receiver.ingest(first, 0), AgentInputReceiveResult::Accepted);
    QCOMPARE(receiver.ingest(first, 0), AgentInputReceiveResult::Duplicate);
    QCOMPARE(receiver.ingest(encoded(message(AgentInputType::PointerMove, 1)), 0),
             AgentInputReceiveResult::Stale);
    for (std::uint64_t sequence = 3;
         sequence <= AgentInputProtocol::MaximumEventsPerSecond + 1; ++sequence)
        QCOMPARE(receiver.ingest(encoded(message(AgentInputType::PointerMove, sequence)), 0),
                 AgentInputReceiveResult::Accepted);
    QCOMPARE(receiver.ingest(encoded(message(AgentInputType::PointerMove, 242)), 0),
             AgentInputReceiveResult::RateLimited);
    QCOMPARE(receiver.ingest(encoded(message(AgentInputType::PointerMove, 243)), 1000),
             AgentInputReceiveResult::Accepted);
}

void AgentInputProtocolTest::preservesCoordinateExtremes() {
    const auto source = message(AgentInputType::PointerMove, 1);
    const auto parsed = AgentInputProtocol::decode(encoded(source));
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->pointerMove.x, 0U);
    QCOMPARE(parsed->pointerMove.y, 65535U);
}

QTEST_MAIN(AgentInputProtocolTest)
#include "tst_agentinputprotocol.moc"
