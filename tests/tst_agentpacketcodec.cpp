#include "AgentPacketCodec.h"

#include <QtTest>

#include <numeric>

class AgentPacketCodecTest : public QObject {
    Q_OBJECT

  private slots:
    void peersExchangeBothDirections();
    void tamperingAndWrongDirectionFailAuthentication();
    void rejectsReplayButAllowsBoundedReordering();
    void channelsHaveIndependentSequences();
    void rejectsMalformedAndOversizePackets();
    void acceptsNewestFirstVideoWindow();
    void largeForwardJumpResetsHistory();
    void tamperedHighSequenceCannotAdvanceWindow();
    void videoWindowDoesNotAffectControlWindow();
};

namespace {
std::vector<unsigned char> key() {
    std::vector<unsigned char> result(32);
    std::iota(result.begin(), result.end(), 1);
    return result;
}

void writeU64(std::vector<unsigned char> &packet, const std::size_t offset,
              const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        packet[offset + static_cast<std::size_t>((56 - shift) / 8)] =
            static_cast<unsigned char>(value >> shift);
}

std::vector<unsigned char> sequencePayload(const std::size_t value) {
    return {static_cast<unsigned char>(value),
            static_cast<unsigned char>(value >> 8),
            static_cast<unsigned char>(value >> 16)};
}
} // namespace

void AgentPacketCodecTest::peersExchangeBothDirections() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec controller(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec controlled(mediaKey, remote::agent::AgentPeerRole::Controlled);
    const QByteArray input("pointer:400,300");
    const auto encrypted = controller.seal(
        remote::agent::AgentChannel::Control,
        {reinterpret_cast<const unsigned char *>(input.constData()),
         static_cast<std::size_t>(input.size())});
    const auto decoded = controlled.open(encrypted);
    QVERIFY(decoded);
    QCOMPARE(decoded.channel, remote::agent::AgentChannel::Control);
    QCOMPARE(decoded.sequence, 1U);
    QCOMPARE(QByteArray(reinterpret_cast<const char *>(decoded.payload.data()),
                        static_cast<qsizetype>(decoded.payload.size())),
             input);

    const std::vector<unsigned char> reply{0, 1, 2, 0xff};
    const auto replyPacket = controlled.seal(remote::agent::AgentChannel::Video, reply);
    const auto replyDecoded = controller.open(replyPacket);
    QVERIFY(replyDecoded);
    QCOMPARE(replyDecoded.payload, reply);
}

void AgentPacketCodecTest::tamperingAndWrongDirectionFailAuthentication() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec controller(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec controlled(mediaKey, remote::agent::AgentPeerRole::Controlled);
    remote::agent::AgentPacketCodec anotherController(mediaKey,
                                                       remote::agent::AgentPeerRole::Controller);
    auto packet = controller.seal(remote::agent::AgentChannel::Control,
                                  std::vector<unsigned char>{1, 2, 3});
    QCOMPARE(anotherController.open(packet).error, remote::agent::PacketError::AuthenticationFailed);
    packet[20] ^= 0x80;
    QCOMPARE(controlled.open(packet).error, remote::agent::PacketError::AuthenticationFailed);
}

void AgentPacketCodecTest::rejectsReplayButAllowsBoundedReordering() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec sender(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec receiver(mediaKey, remote::agent::AgentPeerRole::Controlled);
    std::vector<std::vector<unsigned char>> packets;
    for (unsigned char value = 1; value <= 66; ++value)
        packets.push_back(sender.seal(remote::agent::AgentChannel::Video,
                                      std::span<const unsigned char>(&value, 1)));
    QVERIFY(receiver.open(packets[2]));
    QVERIFY(receiver.open(packets[0]));
    QVERIFY(receiver.open(packets[1]));
    QCOMPARE(receiver.open(packets[1]).error, remote::agent::PacketError::Replay);
    QVERIFY(receiver.open(packets.back()));
    QCOMPARE(receiver.open(packets[0]).error, remote::agent::PacketError::Replay);
}

void AgentPacketCodecTest::channelsHaveIndependentSequences() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec sender(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec receiver(mediaKey, remote::agent::AgentPeerRole::Controlled);
    const std::vector<unsigned char> payload{42};
    const auto control = receiver.open(sender.seal(remote::agent::AgentChannel::Control, payload));
    const auto video = receiver.open(sender.seal(remote::agent::AgentChannel::Video, payload));
    const auto gamepad = receiver.open(sender.seal(remote::agent::AgentChannel::Gamepad, payload));
    const auto clipboard =
        receiver.open(sender.seal(remote::agent::AgentChannel::Clipboard, payload));
    const auto file = receiver.open(sender.seal(remote::agent::AgentChannel::File, payload));
    const auto audio = receiver.open(sender.seal(remote::agent::AgentChannel::Audio, payload));
    QCOMPARE(control.sequence, 1U);
    QCOMPARE(video.sequence, 1U);
    QCOMPARE(gamepad.sequence, 1U);
    QCOMPARE(clipboard.sequence, 1U);
    QCOMPARE(file.sequence, 1U);
    QCOMPARE(audio.sequence, 1U);
}

void AgentPacketCodecTest::rejectsMalformedAndOversizePackets() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec codec(mediaKey, remote::agent::AgentPeerRole::Controller);
    QCOMPARE(codec.open(std::vector<unsigned char>{1, 2, 3}).error,
             remote::agent::PacketError::InvalidFormat);
    std::vector<unsigned char> oversized(remote::agent::AgentPacketCodec::MaximumPayloadSize + 1);
    QVERIFY_THROWS_EXCEPTION(
        std::length_error,
        (void)codec.seal(remote::agent::AgentChannel::Control, oversized));
    QVERIFY_THROWS_EXCEPTION(
        std::invalid_argument,
        remote::agent::AgentPacketCodec(std::vector<unsigned char>(31),
                                         remote::agent::AgentPeerRole::Controller));
}

void AgentPacketCodecTest::acceptsNewestFirstVideoWindow() {
    static_assert(remote::agent::AgentPacketCodec::ReplayWindowBits >= 1024);
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec sender(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec receiver(mediaKey, remote::agent::AgentPeerRole::Controlled);

    std::vector<std::vector<unsigned char>> packets;
    packets.reserve(remote::agent::AgentPacketCodec::ReplayWindowBits + 1);
    for (std::size_t sequence = 1;
         sequence <= remote::agent::AgentPacketCodec::ReplayWindowBits + 1; ++sequence)
        packets.push_back(sender.seal(remote::agent::AgentChannel::Video,
                                      sequencePayload(sequence)));

    QVERIFY(receiver.open(packets.back()));
    for (std::size_t index = packets.size() - 2; index > 0; --index)
        QVERIFY(receiver.open(packets[index]));

    // Sequence 1 is exactly outside a 1024-bit window after sequence 1025.
    QCOMPARE(receiver.open(packets.front()).error, remote::agent::PacketError::Replay);
    // Sequence 2 is inside the window and was already accepted above.
    QCOMPARE(receiver.open(packets[1]).error, remote::agent::PacketError::Replay);
}

void AgentPacketCodecTest::largeForwardJumpResetsHistory() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec sender(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec receiver(mediaKey, remote::agent::AgentPeerRole::Controlled);

    const auto first = sender.seal(remote::agent::AgentChannel::Video, sequencePayload(1));
    QVERIFY(receiver.open(first));

    std::vector<std::vector<unsigned char>> packets;
    packets.reserve(remote::agent::AgentPacketCodec::ReplayWindowBits + 1);
    for (std::size_t sequence = 2;
         sequence <= remote::agent::AgentPacketCodec::ReplayWindowBits + 2; ++sequence)
        packets.push_back(sender.seal(remote::agent::AgentChannel::Video,
                                      sequencePayload(sequence)));

    QVERIFY(receiver.open(packets.back()));
    QCOMPARE(receiver.open(first).error, remote::agent::PacketError::Replay);
    QVERIFY(receiver.open(packets[packets.size() - 2]));
}

void AgentPacketCodecTest::tamperedHighSequenceCannotAdvanceWindow() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec sender(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec receiver(mediaKey, remote::agent::AgentPeerRole::Controlled);

    const auto first = sender.seal(remote::agent::AgentChannel::Video, sequencePayload(1));
    const auto second = sender.seal(remote::agent::AgentChannel::Video, sequencePayload(2));
    QVERIFY(receiver.open(first));

    auto forged = second;
    writeU64(forged, 8, remote::agent::AgentPacketCodec::ReplayWindowBits + 100);
    QCOMPARE(receiver.open(forged).error, remote::agent::PacketError::AuthenticationFailed);
    QVERIFY(receiver.open(second));
    QCOMPARE(receiver.open(second).error, remote::agent::PacketError::Replay);
}

void AgentPacketCodecTest::videoWindowDoesNotAffectControlWindow() {
    const auto mediaKey = key();
    remote::agent::AgentPacketCodec sender(mediaKey, remote::agent::AgentPeerRole::Controller);
    remote::agent::AgentPacketCodec receiver(mediaKey, remote::agent::AgentPeerRole::Controlled);

    std::vector<unsigned char> newestVideo;
    for (std::size_t sequence = 1;
         sequence <= remote::agent::AgentPacketCodec::ReplayWindowBits + 1; ++sequence)
        newestVideo = sender.seal(remote::agent::AgentChannel::Video,
                                  sequencePayload(sequence));
    QVERIFY(receiver.open(newestVideo));

    const std::vector<unsigned char> controlPayload{7, 8, 9};
    const auto control = sender.seal(remote::agent::AgentChannel::Control, controlPayload);
    QVERIFY(receiver.open(control));
}

QTEST_APPLESS_MAIN(AgentPacketCodecTest)
#include "tst_agentpacketcodec.moc"
