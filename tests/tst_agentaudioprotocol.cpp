#include "agent/AgentAudioJitterBuffer.h"
#include "agent/AgentAudioProtocol.h"

#include <QtTest>

using remote::agent::AgentAudioFrame;
using remote::agent::AgentAudioJitterBuffer;
using remote::agent::AgentAudioProtocol;

class AgentAudioProtocolTest final : public QObject {
    Q_OBJECT

  private slots:
    void roundTripsBoundedOpusFrames();
    void rejectsMalformedFrames();
    void reordersAndReportsGapsAcrossWrap();
};

void AgentAudioProtocolTest::roundTripsBoundedOpusFrames() {
    AgentAudioFrame input;
    input.channels = 2;
    input.sampleCount = 960;
    input.sequence = 0xfffffff0U;
    input.timestamp = 0xabcdef01U;
    input.payload = QByteArray(256, '\x5a');
    const auto packet = AgentAudioProtocol::encode(input);
    QVERIFY(packet);
    const auto output = AgentAudioProtocol::decode(*packet);
    QVERIFY(output);
    QCOMPARE(output->channels, input.channels);
    QCOMPARE(output->sampleCount, input.sampleCount);
    QCOMPARE(output->sequence, input.sequence);
    QCOMPARE(output->timestamp, input.timestamp);
    QCOMPARE(output->payload, input.payload);
}

void AgentAudioProtocolTest::rejectsMalformedFrames() {
    AgentAudioFrame frame;
    frame.payload = QByteArray(32, '\x11');
    frame.sampleCount = 961;
    QVERIFY(!AgentAudioProtocol::encode(frame));
    frame.sampleCount = 960;
    frame.channels = 3;
    QVERIFY(!AgentAudioProtocol::encode(frame));
    frame.channels = 2;
    frame.payload = QByteArray(AgentAudioProtocol::MaximumPayloadBytes + 1, '\x22');
    QVERIFY(!AgentAudioProtocol::encode(frame));
    frame.payload = QByteArray(32, '\x33');
    auto packet = AgentAudioProtocol::encode(frame);
    QVERIFY(packet);
    (*packet)[16] = '\x7f';
    QVERIFY(!AgentAudioProtocol::decode(*packet));
    packet = AgentAudioProtocol::encode(frame);
    QVERIFY(packet);
    packet->chop(1);
    QVERIFY(!AgentAudioProtocol::decode(*packet));
}

void AgentAudioProtocolTest::reordersAndReportsGapsAcrossWrap() {
    AgentAudioJitterBuffer buffer;
    const auto makeFrame = [](const std::uint32_t sequence) {
        AgentAudioFrame frame;
        frame.sequence = sequence;
        frame.payload = QByteArray(8, static_cast<char>(sequence));
        return frame;
    };
    QVERIFY(buffer.push(makeFrame(0xffffffffU)));
    QVERIFY(buffer.push(makeFrame(1U)));
    QVERIFY(buffer.push(makeFrame(0U)));
    QCOMPARE(buffer.take().frame.sequence, 0xffffffffU);
    QCOMPARE(buffer.take().frame.sequence, 0U);
    QCOMPARE(buffer.take().frame.sequence, 1U);
    QVERIFY(!buffer.push(makeFrame(0U)));
    QCOMPARE(buffer.latePackets(), std::uint64_t{1});

    buffer.reset();
    QVERIFY(buffer.push(makeFrame(10U)));
    QVERIFY(buffer.push(makeFrame(12U)));
    QVERIFY(buffer.push(makeFrame(13U)));
    QCOMPARE(buffer.take().frame.sequence, 10U);
    QVERIFY(buffer.push(makeFrame(14U)));
    QCOMPARE(buffer.take().result, AgentAudioJitterBuffer::Result::Gap);
    QCOMPARE(buffer.take().frame.sequence, 12U);
    QCOMPARE(buffer.skippedPackets(), std::uint64_t{1});
}

QTEST_MAIN(AgentAudioProtocolTest)
#include "tst_agentaudioprotocol.moc"
