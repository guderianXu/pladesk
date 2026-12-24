#include "agent/AgentClipboardProtocol.h"

#include "core/ClipboardMimeCodec.h"

#include <QImage>
#include <QtTest>

using remote::ClipboardMimeCodec;
using remote::ClipboardPayload;
using remote::agent::AgentClipboardProtocol;
using remote::agent::AgentClipboardReceiver;
using remote::agent::AgentClipboardReceiveResult;

class AgentClipboardProtocolTest final : public QObject {
    Q_OBJECT

  private slots:
    void richPayloadRoundTrip();
    void fragmentsLargePayload();
    void rejectsOutOfOrderAndInvalidImage();
    void preservesEmptyDeclaredText();
};

void AgentClipboardProtocolTest::richPayloadRoundTrip() {
    QImage image(32, 20, QImage::Format_RGBA8888);
    image.fill(QColor(12, 34, 56, 255));
    const auto png = ClipboardMimeCodec::pngFromImage(image);
    QVERIFY(png.has_value());

    ClipboardPayload source;
    source.hasText = true;
    source.text = QStringLiteral("中文 clipboard");
    source.hasHtml = true;
    source.html = QStringLiteral("<b>中文</b>");
    source.hasImage = true;
    source.png = *png;
    const auto fragments = AgentClipboardProtocol::encode(source, 42);
    QVERIFY(fragments.has_value());
    QVERIFY(!fragments->empty());

    AgentClipboardReceiver receiver;
    ClipboardPayload decoded;
    for (std::size_t index = 0; index < fragments->size(); ++index) {
        const auto result = receiver.accept((*fragments)[index], &decoded);
        QCOMPARE(result, index + 1 == fragments->size()
                             ? AgentClipboardReceiveResult::Complete
                             : AgentClipboardReceiveResult::Incomplete);
    }
    QCOMPARE(decoded, source);
}

void AgentClipboardProtocolTest::fragmentsLargePayload() {
    ClipboardPayload source;
    source.hasText = true;
    source.text = QString(AgentClipboardProtocol::MaximumChunkBytes + 100, QChar(u'x'));
    const auto fragments = AgentClipboardProtocol::encode(source, 7);
    QVERIFY(fragments.has_value());
    QVERIFY(fragments->size() >= 2);
    for (const QByteArray &fragment : *fragments)
        QVERIFY(fragment.size() <= AgentClipboardProtocol::MaximumChunkBytes + 32);

    AgentClipboardReceiver receiver;
    ClipboardPayload decoded;
    for (const QByteArray &fragment : *fragments)
        static_cast<void>(receiver.accept(fragment, &decoded));
    QCOMPARE(decoded, source);
}

void AgentClipboardProtocolTest::rejectsOutOfOrderAndInvalidImage() {
    ClipboardPayload source;
    source.hasText = true;
    source.text = QString(AgentClipboardProtocol::MaximumChunkBytes + 100, QChar(u'y'));
    const auto fragments = AgentClipboardProtocol::encode(source, 9);
    QVERIFY(fragments.has_value());
    QVERIFY(fragments->size() >= 2);

    AgentClipboardReceiver receiver;
    ClipboardPayload decoded;
    QCOMPARE(receiver.accept((*fragments)[1], &decoded),
             AgentClipboardReceiveResult::Invalid);

    ClipboardPayload invalidImage;
    invalidImage.hasImage = true;
    invalidImage.png = QByteArrayLiteral("not-a-png");
    QVERIFY(!AgentClipboardProtocol::encode(invalidImage, 10).has_value());
}

void AgentClipboardProtocolTest::preservesEmptyDeclaredText() {
    ClipboardPayload source;
    source.hasText = true;
    const auto fragments = AgentClipboardProtocol::encode(source, 11);
    QVERIFY(fragments.has_value());
    QCOMPARE(fragments->size(), std::size_t(1));

    AgentClipboardReceiver receiver;
    ClipboardPayload decoded;
    QCOMPARE(receiver.accept(fragments->front(), &decoded),
             AgentClipboardReceiveResult::Complete);
    QVERIFY(decoded.hasText);
    QVERIFY(decoded.text.isEmpty());
}

QTEST_MAIN(AgentClipboardProtocolTest)
#include "tst_agentclipboardprotocol.moc"
