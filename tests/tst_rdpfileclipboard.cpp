#include "core/ClipboardMimeCodec.h"
#include "rdp/RdpFileClipboard.h"
#include "rdp/RdpClipboardFeaturePolicy.h"

#include <QFile>
#include <QGuiApplication>
#include <QClipboard>
#include <QMimeData>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

extern "C" {
#include <freerdp/utils/cliprdr_utils.h>
#include <winpr/shell.h>
}

#include <cstdlib>

using remote::ClipboardMimeCodec;
using remote::RdpFileClipboard;

class RdpFileClipboardTest final : public QObject {
    Q_OBJECT

private slots:
    void singleFileCopyAndRange();
    void rejectsUnsupportedSelections();
    void rejectsChangedFileAndOversizedRange();
    void liveClipboardSourceCanBeEncoded();
    void freerdpAllowsLocalFileTransfer();
};

void RdpFileClipboardTest::singleFileCopyAndRange()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("测试文件.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("abcdef", 6), 6);
    file.close();

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    const auto payload = ClipboardMimeCodec::fromMimeData(&mime);
    QVERIFY(payload.hasFile);
    QVERIFY(!payload.hasText);
    QCOMPARE(payload.fileName, QStringLiteral("测试文件.txt"));

    const auto descriptor = RdpFileClipboard::descriptor(payload);
    QVERIFY(descriptor.has_value());
    QVERIFY(!descriptor->contains(path.toUtf8()));
    FILEDESCRIPTORW *files = nullptr;
    UINT32 count = 0;
    QCOMPARE(cliprdr_parse_file_list(
                 reinterpret_cast<const BYTE *>(descriptor->constData()),
                 static_cast<UINT32>(descriptor->size()), &files, &count), 0u);
    QCOMPARE(count, 1u);
    QCOMPARE(files[0].nFileSizeLow, 6u);
    QCOMPARE(files[0].nFileSizeHigh, 0u);
    QCOMPARE(QString::fromUtf16(reinterpret_cast<const char16_t *>(files[0].cFileName)),
             QStringLiteral("测试文件.txt"));
    free(files);

    const auto size = RdpFileClipboard::size(payload);
    QVERIFY(size.has_value());
    QCOMPARE(*size, QByteArray("\x06\0\0\0\0\0\0\0", 8));
    QCOMPARE(RdpFileClipboard::range(payload, 2, 3), QByteArray("cde"));
    QCOMPARE(RdpFileClipboard::range(payload, 6, 3), QByteArray());

    QMimeData gnome;
    gnome.setData(QStringLiteral("x-special/gnome-copied-files"),
                  QByteArray("copy\n") + QUrl::fromLocalFile(path).toEncoded());
    QCOMPARE(ClipboardMimeCodec::fromMimeData(&gnome), payload);
}

void RdpFileClipboardTest::rejectsUnsupportedSelections()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QMimeData directory;
    directory.setUrls({QUrl::fromLocalFile(temp.path())});
    QVERIFY(!ClipboardMimeCodec::fromMimeData(&directory).hasFile);

    QMimeData multiple;
    multiple.setUrls({QUrl::fromLocalFile(temp.path()), QUrl::fromLocalFile("/tmp/other")});
    multiple.setText(QStringLiteral("file:///tmp/private"));
    QVERIFY(!ClipboardMimeCodec::fromMimeData(&multiple).hasFile);
    QVERIFY(!ClipboardMimeCodec::fromMimeData(&multiple).hasText);

    QMimeData gnome;
    gnome.setData(QStringLiteral("x-special/gnome-copied-files"),
                  QByteArray("copy\n") + QUrl::fromLocalFile(temp.path()).toEncoded());
    QVERIFY(!ClipboardMimeCodec::fromMimeData(&gnome).hasFile);

    QMimeData cut;
    cut.setData(QStringLiteral("x-special/gnome-copied-files"),
                QByteArray("cut\nfile:///tmp/private"));
    cut.setText(QStringLiteral("file:///tmp/private"));
    QVERIFY(ClipboardMimeCodec::fromMimeData(&cut).isEmpty());
}

void RdpFileClipboardTest::rejectsChangedFileAndOversizedRange()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("file.bin"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("1234", 4), 4);
    file.close();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    const auto payload = ClipboardMimeCodec::fromMimeData(&mime);
    QVERIFY(payload.hasFile);
    QVERIFY(!RdpFileClipboard::range(payload, 0,
                                    RdpFileClipboard::maximumRangeBytes + 1).has_value());
    QVERIFY(!RdpFileClipboard::range(payload, 5, 1).has_value());

    QVERIFY(file.open(QIODevice::Append));
    QCOMPARE(file.write("5", 1), 1);
    file.close();
    QVERIFY(!RdpFileClipboard::descriptor(payload).has_value());
    QVERIFY(!RdpFileClipboard::size(payload).has_value());
    QVERIFY(!RdpFileClipboard::range(payload, 0, 1).has_value());
}

void RdpFileClipboardTest::liveClipboardSourceCanBeEncoded()
{
    if (!qEnvironmentVariableIsSet("REMOTE_TEST_LIVE_CLIPBOARD"))
        QSKIP("Only run after copying one local file on the desktop");
    const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
    QVERIFY(mime);
    qInfo() << "Clipboard formats:" << mime->formats();
    const auto payload = ClipboardMimeCodec::fromMimeData(mime);
    QVERIFY2(payload.hasFile, "Qt did not recognize a local single-file clipboard payload");
    QVERIFY2(RdpFileClipboard::descriptor(payload).has_value(),
             "The copied file cannot be serialized for CLIPRDR");
}

void RdpFileClipboardTest::freerdpAllowsLocalFileTransfer()
{
    const auto mask = remote::rdpClipboardFeatureMask;
    QVERIFY(mask & CLIPRDR_FLAG_LOCAL_TO_REMOTE);
    QVERIFY(mask & CLIPRDR_FLAG_LOCAL_TO_REMOTE_FILES);
    QVERIFY(mask & CLIPRDR_FLAG_REMOTE_TO_LOCAL);
    QVERIFY(!(mask & CLIPRDR_FLAG_REMOTE_TO_LOCAL_FILES));
}

QTEST_MAIN(RdpFileClipboardTest)
#include "tst_rdpfileclipboard.moc"
