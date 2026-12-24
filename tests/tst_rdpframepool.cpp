#include "rdp/RdpFramePool.h"
#include <QtTest>

class FramePoolTest : public QObject {
    Q_OBJECT
private slots:
    void reusesReleasedStorageWithNewCacheKey()
    {
        remote::RdpFramePool pool;
        QRgb pixels[8] = {};
        QImage view(reinterpret_cast<uchar *>(pixels), 3, 2, 16, QImage::Format_ARGB32);
        QImage frame = pool.copy(view);
        const auto key = frame.cacheKey();
        const auto *storage = frame.constBits();
        frame = {};
        pixels[4] = qRgb(3, 4, 5);
        frame = pool.copy(view);
        QVERIFY(frame.constBits() == storage);
        QVERIFY(frame.cacheKey() != key);
        QCOMPARE(frame.pixel(0, 1), pixels[4]);
        pixels[4] = 0;
        QCOMPARE(frame.pixel(0, 1), qRgb(3, 4, 5));
    }

    void damageAccumulatesAcrossHeldSlotsAndOverflow()
    {
        remote::RdpFramePool pool;
        QImage source(64, 32, QImage::Format_ARGB32);
        source.fill(Qt::black);
        QList<QImage> held;
        qsizetype bytes = 0;
        for (int x = 1; x <= 4; ++x) {
            source.setPixel(x, 5, qRgb(x, 0, 0));
            pool.noteDamage({x, 5, 1, 1});
            held.append(pool.copy(source, true, &bytes));
            QCOMPARE(held.last(), source);
            QCOMPARE(bytes, source.sizeInBytes());
        }
        held.removeFirst();
        for (int x : {5, 6}) {
            source.setPixel(x, 5, qRgb(x, 0, 0));
            pool.noteDamage({x, 5, 1, 1});
        }
        QCOMPARE(pool.copy(source, true, &bytes), source);
        QCOMPARE(bytes, 5 * 4);
        QCOMPARE(held.first().pixel(3, 5), qRgb(0, 0, 0));
    }

    void paddedRowsAndUnknownDamage()
    {
        remote::RdpFramePool pool;
        QRgb pixels[16] = {};
        QImage source(reinterpret_cast<uchar *>(pixels), 3, 4, 16, QImage::Format_ARGB32);
        qsizetype bytes = 0;
        QCOMPARE(pool.copy(source), source);
        pixels[6] = pixels[10] = qRgb(42, 1, 2);
        pool.noteDamage({2, 1, 1, 2});
        QCOMPARE(pool.copy(source, true, &bytes), source);
        QCOMPARE(bytes, 8);
        for (const QRect damage : {QRect(), QRect(-1, 0, 2, 2), QRect(2, 1, 2, 4)}) {
            ++pixels[0];
            pool.noteDamage(damage);
            pool.noteDamage({1, 1, 1, 1});
            QCOMPARE(pool.copy(source, true, &bytes), source);
            QCOMPARE(bytes, 48);
        }
        ++pixels[0];
        QCOMPARE(pool.copy(source, true, &bytes), source);
        QCOMPARE(bytes, 48);
    }

    void fullPublicationInvalidatesOtherSlots()
    {
        remote::RdpFramePool pool;
        QImage source(64, 32, QImage::Format_ARGB32);
        source.fill(Qt::black);
        QImage held = pool.copy(source);
        source.fill(Qt::green);
        QCOMPARE(pool.copy(source), source);
        held = {};
        pool.noteDamage({1, 1, 1, 1});
        QCOMPARE(pool.copy(source, true), source);
    }

    void retainedSnapshotsSurviveOverflowResizeAndClear()
    {
        remote::RdpFramePool pool;
        QImage source(32, 16, QImage::Format_ARGB32);
        QList<QImage> frames;
        for (int i = 0; i < 6; ++i) {
            source.fill(qRgb(i, 0, 0));
            frames.append(pool.copy(source));
        }
        source = QImage(64, 32, QImage::Format_ARGB32);
        source.fill(Qt::green);
        QCOMPARE(pool.copy(source), source);
        pool.clear();
        for (int i = 0; i < frames.size(); ++i)
            QCOMPARE(frames[i].pixel(0, 0), qRgb(i, 0, 0));
        QVERIFY(pool.copy({}).isNull());
    }
};

QTEST_APPLESS_MAIN(FramePoolTest)
#include "tst_rdpframepool.moc"
