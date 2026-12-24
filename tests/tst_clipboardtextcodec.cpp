#include "core/ClipboardTextCodec.h"

#include <QTest>

namespace remote {

class ClipboardTextCodecTest final : public QObject {
    Q_OBJECT
private slots:
    void roundTripsUnicode();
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
