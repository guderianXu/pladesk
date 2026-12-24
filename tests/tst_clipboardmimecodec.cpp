#include "core/ClipboardMimeCodec.h"

#include <QImage>
#include <QMimeData>
#include <QTest>

using remote::ClipboardMimeCodec;
using remote::ClipboardPayload;

class ClipboardMimeCodecTest final : public QObject {
    Q_OBJECT

private slots:
    void htmlRoundTrip();
    void imageRoundTripThroughDib();
    void mimePayloadRoundTrip();
    void rejectsOversizedPayloads();
};

void ClipboardMimeCodecTest::htmlRoundTrip()
{
    const QString html = QStringLiteral(
        "<p style=\"color:#123456\">中文 <b>rich</b> text</p>");
    const auto encoded = ClipboardMimeCodec::encodeHtmlFormat(html);
    QVERIFY(encoded.has_value());
    QVERIFY(encoded->contains("StartHTML:"));
    const auto decoded = ClipboardMimeCodec::decodeHtmlFormat(encoded->constData(),
                                                               encoded->size());
    QVERIFY(decoded.has_value());
    QVERIFY(decoded->contains(QStringLiteral("中文")));
    QVERIFY(decoded->contains(QStringLiteral("<b>rich</b>")));
}

void ClipboardMimeCodecTest::imageRoundTripThroughDib()
{
    QImage source(37, 23, QImage::Format_ARGB32);
    source.fill(QColor(12, 34, 56, 210));
    source.setPixelColor(9, 7, QColor(250, 100, 20, 255));

    const auto png = ClipboardMimeCodec::pngFromImage(source);
    QVERIFY(png.has_value());
    const auto dib = ClipboardMimeCodec::encodeDib(*png);
    QVERIFY(dib.has_value());
    QVERIFY(!dib->isEmpty());
    const auto decodedPng = ClipboardMimeCodec::decodeDib(dib->constData(), dib->size());
    QVERIFY(decodedPng.has_value());
    const auto decoded = ClipboardMimeCodec::imageFromPng(*decodedPng);
    QVERIFY(decoded.has_value());
    QCOMPARE(decoded->size(), source.size());
    QCOMPARE(decoded->pixelColor(9, 7), source.pixelColor(9, 7));
}

void ClipboardMimeCodecTest::mimePayloadRoundTrip()
{
    QMimeData source;
    source.setText(QStringLiteral("plain 中文"));
    source.setHtml(QStringLiteral("<p><em>plain 中文</em></p>"));
    QImage image(8, 6, QImage::Format_RGB32);
    image.fill(QColor(90, 80, 70));
    source.setImageData(image);

    const ClipboardPayload payload = ClipboardMimeCodec::fromMimeData(&source);
    QVERIFY(payload.hasText);
    QVERIFY(payload.hasHtml);
    QVERIFY(payload.hasImage);
    const auto restored = ClipboardMimeCodec::toMimeData(payload);
    QVERIFY(restored);
    QCOMPARE(restored->text(), source.text());
    QCOMPARE(restored->html(), source.html());
    const ClipboardPayload second = ClipboardMimeCodec::fromMimeData(restored.get());
    QCOMPARE(second, payload);
}

void ClipboardMimeCodecTest::rejectsOversizedPayloads()
{
    QByteArray oversized(ClipboardMimeCodec::maximumImageBytes + 1, 'x');
    QVERIFY(!ClipboardMimeCodec::normalizedPng(oversized).has_value());
    QVERIFY(!ClipboardMimeCodec::decodeDib(
        oversized.constData(), ClipboardMimeCodec::maximumProtocolImageBytes + 1).has_value());

    QMimeData mime;
    mime.setHtml(QString(ClipboardMimeCodec::maximumHtmlBytes + 1, QChar(u'x')));
    const ClipboardPayload payload = ClipboardMimeCodec::fromMimeData(&mime);
    QVERIFY(!payload.hasHtml);
}

QTEST_MAIN(ClipboardMimeCodecTest)
#include "tst_clipboardmimecodec.moc"
