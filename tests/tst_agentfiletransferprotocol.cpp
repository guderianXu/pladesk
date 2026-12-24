#include "agent/AgentFileTransferProtocol.h"

#include <QtTest>

using remote::agent::AgentFileMessageType;
using remote::agent::AgentFileTransferProtocol;

class AgentFileTransferProtocolTest final : public QObject {
    Q_OBJECT

  private slots:
    void offerAndChunkRoundTrip();
    void rejectsUnsafeNamesAndBounds();
    void rejectsMalformedMessages();
};

void AgentFileTransferProtocolTest::offerAndChunkRoundTrip() {
    const QByteArray hash(AgentFileTransferProtocol::Sha256Bytes, '\x5a');
    const auto offer = AgentFileTransferProtocol::offer(41, QStringView(u"报告.png"), 70000, hash);
    QVERIFY(offer.has_value());
    const auto decodedOffer = AgentFileTransferProtocol::decode(*offer);
    QVERIFY(decodedOffer.has_value());
    QCOMPARE(decodedOffer->type, AgentFileMessageType::Offer);
    QCOMPARE(decodedOffer->transferId, std::uint64_t{41});
    QCOMPARE(decodedOffer->fileName, QStringLiteral("报告.png"));
    QCOMPARE(decodedOffer->fileSize, std::uint64_t{70000});
    QCOMPARE(decodedOffer->sha256, hash);

    const QByteArray bytes("payload\0bytes", 13);
    const auto chunk = AgentFileTransferProtocol::chunk(41, 65536, bytes);
    QVERIFY(chunk.has_value());
    const auto decodedChunk = AgentFileTransferProtocol::decode(*chunk);
    QVERIFY(decodedChunk.has_value());
    QCOMPARE(decodedChunk->type, AgentFileMessageType::Chunk);
    QCOMPARE(decodedChunk->offset, std::uint64_t{65536});
    QCOMPARE(decodedChunk->chunk, bytes);

    for (const auto type : {AgentFileMessageType::Accept, AgentFileMessageType::Reject,
                            AgentFileMessageType::Complete, AgentFileMessageType::Finished,
                            AgentFileMessageType::Cancel}) {
        const auto message = AgentFileTransferProtocol::simple(type, 41);
        QVERIFY(message.has_value());
        QCOMPARE(AgentFileTransferProtocol::decode(*message)->type, type);
    }
}

void AgentFileTransferProtocolTest::rejectsUnsafeNamesAndBounds() {
    const QByteArray hash(AgentFileTransferProtocol::Sha256Bytes, '\x01');
    for (const QString &name : {QString(), QStringLiteral("."), QStringLiteral(".."),
                                QStringLiteral("../secret"), QStringLiteral("a/b"),
                                QStringLiteral("a\\b"), QStringLiteral("bad\nname")})
        QVERIFY(!AgentFileTransferProtocol::offer(1, name, 1, hash).has_value());
    QVERIFY(!AgentFileTransferProtocol::offer(0, QStringView(u"ok.bin"), 1, hash).has_value());
    QVERIFY(!AgentFileTransferProtocol::offer(
                 1, QString(AgentFileTransferProtocol::MaximumFileNameBytes + 1, u'a'), 1, hash)
                 .has_value());
    QVERIFY(!AgentFileTransferProtocol::offer(1, QStringView(u"ok.bin"),
                                              AgentFileTransferProtocol::MaximumFileBytes + 1, hash)
                 .has_value());
    QVERIFY(!AgentFileTransferProtocol::offer(1, QStringView(u"ok.bin"), 1, QByteArray(31, 'x'))
                 .has_value());
    QVERIFY(!AgentFileTransferProtocol::chunk(
                 1, 0, QByteArray(AgentFileTransferProtocol::MaximumChunkBytes + 1, 'x'))
                 .has_value());
}

void AgentFileTransferProtocolTest::rejectsMalformedMessages() {
    const QByteArray hash(AgentFileTransferProtocol::Sha256Bytes, '\x02');
    QByteArray offer = *AgentFileTransferProtocol::offer(9, QStringView(u"safe.txt"), 4, hash);
    QByteArray damaged = offer;
    damaged[0] = 'X';
    QVERIFY(!AgentFileTransferProtocol::decode(damaged).has_value());
    damaged = offer;
    damaged[6] = 1;
    QVERIFY(!AgentFileTransferProtocol::decode(damaged).has_value());
    damaged = offer;
    damaged.chop(1);
    QVERIFY(!AgentFileTransferProtocol::decode(damaged).has_value());
    damaged = *AgentFileTransferProtocol::simple(AgentFileMessageType::Accept, 9);
    damaged.append('x');
    QVERIFY(!AgentFileTransferProtocol::decode(damaged).has_value());
    QVERIFY(!AgentFileTransferProtocol::decode(QByteArray("short")).has_value());
}

QTEST_MAIN(AgentFileTransferProtocolTest)
#include "tst_agentfiletransferprotocol.moc"
