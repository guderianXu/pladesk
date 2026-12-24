#include "agent/AgentAudioCodec.h"

#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>

using remote::agent::AgentAudioCodec;

class AgentAudioCodecTest final : public QObject {
    Q_OBJECT

  private slots:
    void rejectsInvalidPcmShape();
    void opusRoundTrip();
};

void AgentAudioCodecTest::rejectsInvalidPcmShape() {
    AgentAudioCodec codec;
    QVERIFY(!codec.encodePcm(QByteArray(100, '\0'), 2));
    QVERIFY(!codec.encodePcm(QByteArray(AgentAudioCodec::DefaultFrameSamples * 4, '\0'), 3));
    QVERIFY(!codec.decodeOpus(QByteArray{}, 2));
}

void AgentAudioCodecTest::opusRoundTrip() {
    AgentAudioCodec codec;
    if (!AgentAudioCodec::compiled())
        QSKIP("FFmpeg audio support is not compiled in");
    QVERIFY2(codec.status().available, qPrintable(codec.status().error));
    constexpr int channels = 2;
    QByteArray pcm(AgentAudioCodec::DefaultFrameSamples * channels *
                       AgentAudioCodec::BytesPerSample,
                   Qt::Uninitialized);
    auto *samples = reinterpret_cast<std::int16_t *>(pcm.data());
    for (int index = 0; index < AgentAudioCodec::DefaultFrameSamples; ++index) {
        const auto value = static_cast<std::int16_t>(
            std::sin(index * 2.0 * 3.14159265358979323846 * 440.0 / 48'000.0) * 12'000.0);
        samples[index * channels] = value;
        samples[index * channels + 1] = value;
    }
    const auto opus = codec.encodePcm(pcm, channels);
    QVERIFY2(opus, qPrintable(codec.status().error));
    QVERIFY(opus->size() <= remote::agent::AgentAudioProtocol::MaximumPayloadBytes);
    const auto decoded = codec.decodeOpus(*opus, channels);
    QVERIFY2(decoded, qPrintable(codec.status().error));
    QCOMPARE(decoded->size(), pcm.size());
    QVERIFY(std::any_of(decoded->cbegin(), decoded->cend(), [](const char byte) { return byte != 0; }));
}

QTEST_MAIN(AgentAudioCodecTest)
#include "tst_agentaudiocodec.moc"
