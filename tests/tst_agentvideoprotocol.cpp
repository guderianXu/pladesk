#include "AgentVideoProtocol.h"

#include <QtTest>

#include <algorithm>
#include <array>
#include <cstdint>

using namespace remote::agent;

class AgentVideoProtocolTest final : public QObject {
    Q_OBJECT

  private slots:
    void roundTrip();
    void roundTripsAllCodecs();
    void acceptsOutOfOrderAndExactDuplicates();
    void waitsForMissingChunkThenCompletes();
    void newerFrameEvictsOlderIncompleteWork();
    void rejectsMalformedAndInconsistentChunks();
    void rejectsUnknownCodec();
    void rejectsInvalidBoundsAndAllocationAbuse();
    void resetClearsDeliveryState();
};

namespace {

constexpr int FrameIdOffset = 8;
constexpr int TimestampOffset = 16;
constexpr int WidthOffset = 24;
constexpr int HeightOffset = 28;
constexpr int TotalBytesOffset = 32;
constexpr int ChunkIndexOffset = 36;
constexpr int ChunkCountOffset = 40;
constexpr int ChunkBytesOffset = 44;

void writeU16(QByteArray &bytes, const int offset, const std::uint16_t value) {
    bytes[offset] = static_cast<char>(value >> 8);
    bytes[offset + 1] = static_cast<char>(value);
}

void writeU32(QByteArray &bytes, const int offset, const std::uint32_t value) {
    bytes[offset] = static_cast<char>(value >> 24);
    bytes[offset + 1] = static_cast<char>(value >> 16);
    bytes[offset + 2] = static_cast<char>(value >> 8);
    bytes[offset + 3] = static_cast<char>(value);
}

void writeU64(QByteArray &bytes, const int offset, const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        bytes[offset + (56 - shift) / 8] = static_cast<char>(value >> shift);
}

AgentVideoFrame frame(const std::uint64_t id, const qsizetype encodedBytes = 130'000) {
    AgentVideoFrame result;
    result.frameId = id;
    result.captureTimestampMicros = 1'700'000'000'000ULL + id;
    result.width = 1'920;
    result.height = 1'080;
    result.encoded.resize(encodedBytes);
    for (qsizetype index = 0; index < encodedBytes; ++index)
        result.encoded[index] = static_cast<char>((index * 31 + id) & 0xff);
    return result;
}

AgentVideoFrame codecFrame(const AgentVideoCodec codec, const std::uint64_t id,
                           const qsizetype encodedBytes = 130'000) {
    auto result = frame(id, encodedBytes);
    result.codec = codec;
    if (codec != AgentVideoCodec::Jpeg && encodedBytes >= 4) {
        result.encoded[0] = 0;
        result.encoded[1] = 0;
        result.encoded[2] = 0;
        result.encoded[3] = 1;
    }
    return result;
}

std::vector<QByteArray> fragmentsFor(const AgentVideoFrame &source) {
    AgentVideoFragmenter fragmenter;
    const auto fragments = fragmenter.fragment(source);
    Q_ASSERT(fragments.has_value());
    return *fragments;
}

QByteArray allocationAbuseHeader() {
    QByteArray header(static_cast<qsizetype>(AgentVideoProtocol::WireHeaderSize), '\0');
    for (std::size_t index = 0; index < AgentVideoProtocol::Magic.size(); ++index)
        header[static_cast<qsizetype>(index)] =
            static_cast<char>(AgentVideoProtocol::Magic[index]);
    header[4] = static_cast<char>(AgentVideoProtocol::Version);
    header[5] = static_cast<char>(AgentVideoCodec::Jpeg);
    writeU16(header, 6, static_cast<std::uint16_t>(AgentVideoProtocol::WireHeaderSize));
    writeU64(header, FrameIdOffset, 99);
    writeU64(header, TimestampOffset, 123);
    writeU32(header, WidthOffset, 1'920);
    writeU32(header, HeightOffset, 1'080);
    writeU32(header, TotalBytesOffset,
             static_cast<std::uint32_t>(AgentVideoProtocol::MaximumEncodedFrameBytes));
    writeU32(header, ChunkIndexOffset, 0);
    writeU32(header, ChunkCountOffset, AgentVideoProtocol::MaximumChunkCount);
    writeU32(header, ChunkBytesOffset, 1);
    return header;
}

} // namespace

void AgentVideoProtocolTest::roundTrip() {
    const auto source = frame(1);
    AgentVideoFragmenter fragmenter;
    const auto fragments = fragmenter.fragment(source);
    QVERIFY(fragments.has_value());
    QCOMPARE(fragments->size(), 3U);
    for (const auto &payload : *fragments)
        QVERIFY(static_cast<std::size_t>(payload.size()) <
                AgentVideoProtocol::MaximumDataChannelPayload);

    AgentVideoReassembler reassembler;
    AgentVideoFrame completed;
    for (std::size_t index = 0; index < fragments->size(); ++index) {
        const auto result = reassembler.ingest((*fragments)[index], &completed);
        if (index + 1 == fragments->size())
            QVERIFY(result == AgentVideoPushResult::Completed);
        else
            QVERIFY(result == AgentVideoPushResult::Accepted);
    }
    QCOMPARE(completed.codec, source.codec);
    QCOMPARE(completed.frameId, source.frameId);
    QCOMPARE(completed.captureTimestampMicros, source.captureTimestampMicros);
    QCOMPARE(completed.width, source.width);
    QCOMPARE(completed.height, source.height);
    QCOMPARE(completed.encoded, source.encoded);
    QVERIFY(!reassembler.hasPending());
    QCOMPARE(reassembler.lastDeliveredFrameId(), source.frameId);
}

void AgentVideoProtocolTest::roundTripsAllCodecs() {
    const std::array codecs = {AgentVideoCodec::Jpeg, AgentVideoCodec::H264,
                                AgentVideoCodec::Hevc};
    std::uint64_t frameId = 50;
    for (const auto codec : codecs) {
        const auto source = codecFrame(codec, frameId++);
        AgentVideoFragmenter fragmenter;
        const auto fragments = fragmenter.fragment(source);
        QVERIFY(fragments.has_value());

        AgentVideoReassembler reassembler;
        AgentVideoFrame completed;
        for (std::size_t index = 0; index < fragments->size(); ++index) {
            const auto result = reassembler.ingest((*fragments)[index], &completed);
            if (index + 1 == fragments->size())
                QVERIFY(result == AgentVideoPushResult::Completed);
            else
                QVERIFY(result == AgentVideoPushResult::Accepted);
        }
        QCOMPARE(completed.codec, source.codec);
        QCOMPARE(completed.encoded, source.encoded);
        QCOMPARE(completed.width, source.width);
        QCOMPARE(completed.height, source.height);
    }
}

void AgentVideoProtocolTest::acceptsOutOfOrderAndExactDuplicates() {
    const auto source = frame(2, 200'000);
    const auto fragments = fragmentsFor(source);
    QCOMPARE(fragments.size(), 5U);

    AgentVideoReassembler reassembler;
    QVERIFY(reassembler.ingest(fragments[3]) == AgentVideoPushResult::Accepted);
    QVERIFY(reassembler.ingest(fragments[3]) == AgentVideoPushResult::Duplicate);
    QVERIFY(reassembler.ingest(fragments[0]) == AgentVideoPushResult::Accepted);
    QVERIFY(reassembler.ingest(fragments[4]) == AgentVideoPushResult::Accepted);
    QVERIFY(reassembler.ingest(fragments[1]) == AgentVideoPushResult::Accepted);
    AgentVideoFrame completed;
    QVERIFY(reassembler.ingest(fragments[2], &completed) == AgentVideoPushResult::Completed);
    QCOMPARE(completed.encoded, source.encoded);
}

void AgentVideoProtocolTest::waitsForMissingChunkThenCompletes() {
    const auto source = frame(3);
    const auto fragments = fragmentsFor(source);
    AgentVideoReassembler reassembler;
    QVERIFY(reassembler.ingest(fragments[0]) == AgentVideoPushResult::Accepted);
    QVERIFY(reassembler.ingest(fragments[2]) == AgentVideoPushResult::Accepted);
    QVERIFY(reassembler.hasPending());

    AgentVideoFrame completed;
    QVERIFY(reassembler.ingest(fragments[1], &completed) == AgentVideoPushResult::Completed);
    QCOMPARE(completed.encoded, source.encoded);
    QVERIFY(!reassembler.hasPending());
}

void AgentVideoProtocolTest::newerFrameEvictsOlderIncompleteWork() {
    const auto older = frame(10);
    const auto newer = frame(11);
    const auto oldFragments = fragmentsFor(older);
    const auto newFragments = fragmentsFor(newer);

    AgentVideoReassembler reassembler;
    QVERIFY(reassembler.ingest(oldFragments[0]) == AgentVideoPushResult::Accepted);
    QVERIFY(reassembler.ingest(newFragments[0]) == AgentVideoPushResult::Accepted);
    for (std::size_t index = 1; index < newFragments.size(); ++index)
        QVERIFY(reassembler.ingest(newFragments[index]) ==
                (index + 1 == newFragments.size() ? AgentVideoPushResult::Completed
                                                   : AgentVideoPushResult::Accepted));
    QVERIFY(reassembler.ingest(oldFragments[1]) == AgentVideoPushResult::Stale);
    QCOMPARE(reassembler.lastDeliveredFrameId(), newer.frameId);
}

void AgentVideoProtocolTest::rejectsMalformedAndInconsistentChunks() {
    const auto source = frame(20);
    const auto fragments = fragmentsFor(source);
    AgentVideoReassembler reassembler;

    QByteArray truncated = fragments.front();
    truncated.chop(1);
    QVERIFY(reassembler.ingest(truncated) == AgentVideoPushResult::Rejected);

    QByteArray badMagic = fragments.front();
    badMagic[0] ^= 0x40;
    QVERIFY(reassembler.ingest(badMagic) == AgentVideoPushResult::Rejected);

    QByteArray badVersion = fragments.front();
    badVersion[4] = 2;
    QVERIFY(reassembler.ingest(badVersion) == AgentVideoPushResult::Rejected);

    QByteArray badHeaderSize = fragments.front();
    writeU16(badHeaderSize, 6, 51);
    QVERIFY(reassembler.ingest(badHeaderSize) == AgentVideoPushResult::Rejected);

    QByteArray badChunkSize = fragments.front();
    writeU32(badChunkSize, ChunkBytesOffset,
             static_cast<std::uint32_t>(badChunkSize.size()));
    QVERIFY(reassembler.ingest(badChunkSize) == AgentVideoPushResult::Rejected);

    QVERIFY(reassembler.ingest(fragments[0]) == AgentVideoPushResult::Accepted);
    QByteArray inconsistent = fragments[1];
    writeU32(inconsistent, WidthOffset, source.width + 1);
    QVERIFY(reassembler.ingest(inconsistent) == AgentVideoPushResult::Rejected);
    QVERIFY(!reassembler.hasPending());

    QVERIFY(reassembler.ingest(fragments[0]) == AgentVideoPushResult::Accepted);
    QByteArray conflictingDuplicate = fragments[0];
    conflictingDuplicate[AgentVideoProtocol::WireHeaderSize] ^= 0x01;
    QVERIFY(reassembler.ingest(conflictingDuplicate) == AgentVideoPushResult::Rejected);
    QVERIFY(!reassembler.hasPending());

    const auto invalidAccessUnit = frame(21);
    auto invalidCodecFragments = fragmentsFor(invalidAccessUnit);
    for (auto &part : invalidCodecFragments)
        part[5] = static_cast<char>(AgentVideoCodec::H264);
    for (std::size_t index = 0; index < invalidCodecFragments.size(); ++index) {
        const auto result = reassembler.ingest(invalidCodecFragments[index]);
        if (index + 1 == invalidCodecFragments.size())
            QVERIFY(result == AgentVideoPushResult::Rejected);
        else
            QVERIFY(result == AgentVideoPushResult::Accepted);
    }
    QVERIFY(!reassembler.hasPending());
}

void AgentVideoProtocolTest::rejectsUnknownCodec() {
    const auto source = frame(25, 1);
    const auto fragments = fragmentsFor(source);
    AgentVideoReassembler reassembler;

    QByteArray unknown = fragments.front();
    unknown[5] = static_cast<char>(0);
    QVERIFY(reassembler.ingest(unknown) == AgentVideoPushResult::Rejected);
    unknown[5] = static_cast<char>(4);
    QVERIFY(reassembler.ingest(unknown) == AgentVideoPushResult::Rejected);

    AgentVideoFragmenter fragmenter;
    auto invalid = frame(26, 1);
    invalid.codec = static_cast<AgentVideoCodec>(0);
    QVERIFY(!fragmenter.fragment(invalid).has_value());
    invalid = frame(27, 1);
    invalid.codec = static_cast<AgentVideoCodec>(4);
    QVERIFY(!fragmenter.fragment(invalid).has_value());
}

void AgentVideoProtocolTest::rejectsInvalidBoundsAndAllocationAbuse() {
    AgentVideoFragmenter fragmenter;
    auto invalid = frame(30, 1);

    invalid.frameId = 0;
    QVERIFY(!fragmenter.fragment(invalid).has_value());
    invalid = frame(30, 1);
    invalid.width = 0;
    QVERIFY(!fragmenter.fragment(invalid).has_value());
    invalid = frame(30, 1);
    invalid.width = static_cast<std::uint32_t>(AgentVideoProtocol::MaximumWidth + 1);
    QVERIFY(!fragmenter.fragment(invalid).has_value());
    invalid = frame(30, 1);
    invalid.width = 10'000;
    invalid.height = 10'000;
    QVERIFY(!fragmenter.fragment(invalid).has_value());
    invalid = frame(30, 0);
    QVERIFY(!fragmenter.fragment(invalid).has_value());
    invalid = frame(30, 1);
    invalid.codec = static_cast<AgentVideoCodec>(99);
    QVERIFY(!fragmenter.fragment(invalid).has_value());

    invalid = codecFrame(AgentVideoCodec::H264, 30, 1);
    QVERIFY(!fragmenter.fragment(invalid).has_value());
    invalid = codecFrame(AgentVideoCodec::Hevc, 30, 1);
    QVERIFY(!fragmenter.fragment(invalid).has_value());

    auto tooLarge = frame(30, static_cast<qsizetype>(AgentVideoProtocol::MaximumEncodedFrameBytes + 1));
    QVERIFY(!fragmenter.fragment(tooLarge).has_value());

    const auto accepted = fragmenter.fragment(frame(31, 1));
    QVERIFY(accepted.has_value());
    QVERIFY(!fragmenter.fragment(frame(31, 1)).has_value());

    AgentVideoReassembler reassembler;
    QByteArray hugeHeader = allocationAbuseHeader();
    hugeHeader.append('\0');
    QVERIFY(reassembler.ingest(hugeHeader) == AgentVideoPushResult::Accepted);
    QVERIFY(reassembler.hasPending());
    reassembler.reset();
    QVERIFY(!reassembler.hasPending());

    QByteArray impossible = allocationAbuseHeader();
    writeU32(impossible, ChunkCountOffset, AgentVideoProtocol::MaximumChunkCount + 1);
    QVERIFY(reassembler.ingest(impossible) == AgentVideoPushResult::Rejected);
    QVERIFY(!reassembler.hasPending());

    QByteArray giantPayload(static_cast<qsizetype>(AgentVideoProtocol::MaximumDataChannelPayload),
                            '\0');
    QVERIFY(reassembler.ingest(giantPayload) == AgentVideoPushResult::Rejected);
}

void AgentVideoProtocolTest::resetClearsDeliveryState() {
    const auto first = frame(40, 1);
    const auto second = frame(1, 1);
    const auto firstFragments = fragmentsFor(first);
    const auto secondFragments = fragmentsFor(second);
    AgentVideoReassembler reassembler;
    AgentVideoFrame completed;
    QVERIFY(reassembler.ingest(firstFragments.front(), &completed) ==
            AgentVideoPushResult::Completed);
    QCOMPARE(reassembler.lastDeliveredFrameId(), first.frameId);
    QVERIFY(reassembler.ingest(firstFragments.front()) == AgentVideoPushResult::Stale);

    reassembler.reset();
    QCOMPARE(reassembler.lastDeliveredFrameId(), 0U);
    QVERIFY(reassembler.ingest(secondFragments.front(), &completed) ==
            AgentVideoPushResult::Completed);
    QCOMPARE(completed.frameId, second.frameId);
}

QTEST_GUILESS_MAIN(AgentVideoProtocolTest)

#include "tst_agentvideoprotocol.moc"
