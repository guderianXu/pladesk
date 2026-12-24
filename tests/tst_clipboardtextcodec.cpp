#include "core/ClipboardTextCodec.h"

#include <QTest>

namespace remote {

class ClipboardTextCodecTest final : public QObject {
    Q_OBJECT
private slots:
    void roundTripsUnicode();
    void handlesUnalignedLittleEndianText();
    void handlesEmptyAndMaximumSize();
    void acceptsMissingAndRepeatedTerminators();
    void rejectsMalformedAndOversizedData();
};

void ClipboardTextCodecTest::roundTripsUnicode()
{
    const QString input = QStringLiteral("中文 clipboard 🚀\r\nline 2");
    const auto encoded = ClipboardTextCodec::encode(input);
    QVERIFY(encoded.has_value());
    QCOMPARE(encoded->right(2), QByteArray(2, '\0'));
    QCOMPARE(ClipboardTextCodec::decode(encoded->data(), encoded->size()),
             std::optional<QString>(input));
}

void ClipboardTextCodecTest::handlesUnalignedLittleEndianText()
{
    const QString text = QStringLiteral("中\0A🚀");
    const QByteArray wire = QByteArray::fromHex("2d4e000041003dd880de0000");
    QCOMPARE(ClipboardTextCodec::encode(text), std::optional<QByteArray>(wire));
    const QByteArray packet = QByteArray(1, 'x') + wire;
    QCOMPARE(ClipboardTextCodec::decode(packet.constData() + 1, wire.size()),
             std::optional<QString>(text));
}

void ClipboardTextCodecTest::handlesEmptyAndMaximumSize()
{
    QCOMPARE(ClipboardTextCodec::encode(QString()), std::optional<QByteArray>(QByteArray(2, 0)));
    QCOMPARE(ClipboardTextCodec::decode(nullptr, 0), std::optional<QString>(QString()));
    const QString text(ClipboardTextCodec::maximumEncodedBytes / 2 - 1, QChar(u'中'));
    const auto wire = ClipboardTextCodec::encode(text);
    QVERIFY(wire.has_value());
    QCOMPARE(wire->size(), ClipboardTextCodec::maximumEncodedBytes);
    QCOMPARE(ClipboardTextCodec::decode(wire->constData(), wire->size()),
             std::optional<QString>(text));
}

void ClipboardTextCodecTest::acceptsMissingAndRepeatedTerminators()
{
    const QByteArray noTerminator = QByteArray::fromHex("41004200");
    QCOMPARE(ClipboardTextCodec::decode(noTerminator.data(), noTerminator.size()),
             std::optional<QString>(QStringLiteral("AB")));
    const QByteArray repeated = QByteArray::fromHex("410000000000");
    QCOMPARE(ClipboardTextCodec::decode(repeated.data(), repeated.size()),
             std::optional<QString>(QStringLiteral("A")));
}

void ClipboardTextCodecTest::rejectsMalformedAndOversizedData()
{
    const char byte = 0;
    QVERIFY(!ClipboardTextCodec::decode(&byte, 1).has_value());
    QVERIFY(!ClipboardTextCodec::decode(nullptr, 2).has_value());
    const QString tooLarge(ClipboardTextCodec::maximumEncodedBytes / 2, QChar(u'x'));
    QVERIFY(!ClipboardTextCodec::encode(tooLarge).has_value());
}

} // namespace remote

QTEST_GUILESS_MAIN(remote::ClipboardTextCodecTest)
#include "tst_clipboardtextcodec.moc"
