#include "rdp/FallbackFrameCoalescer.h"

#include <QTest>

using remote::FallbackFrameCoalescer;

class FallbackFrameCoalescerTest final : public QObject {
    Q_OBJECT

private slots:
    void waitsForQuietWindow();
    void adjacentBlocksMoveQuietDeadline();
    void continuousUpdatesRespectMaximumLatency();
    void markerPublicationCanCancelFallback();
};

void FallbackFrameCoalescerTest::waitsForQuietWindow()
{
    FallbackFrameCoalescer coalescer;
    const auto start = FallbackFrameCoalescer::TimePoint{};
    coalescer.schedule(start);
    QVERIFY(coalescer.pending());
    QVERIFY(!coalescer.consumeIfDue(start + FallbackFrameCoalescer::quietWindow -
                                    std::chrono::nanoseconds{1}));
    QVERIFY(coalescer.consumeIfDue(start + FallbackFrameCoalescer::quietWindow));
    QVERIFY(!coalescer.pending());
}

void FallbackFrameCoalescerTest::adjacentBlocksMoveQuietDeadline()
{
    FallbackFrameCoalescer coalescer;
    const auto start = FallbackFrameCoalescer::TimePoint{};
    coalescer.schedule(start);
    coalescer.schedule(start + std::chrono::milliseconds{6});
    QVERIFY(!coalescer.consumeIfDue(start + std::chrono::milliseconds{8}));
    QVERIFY(coalescer.consumeIfDue(start + std::chrono::milliseconds{14}));
}

void FallbackFrameCoalescerTest::continuousUpdatesRespectMaximumLatency()
{
    FallbackFrameCoalescer coalescer;
    const auto start = FallbackFrameCoalescer::TimePoint{};
    for (int millisecond = 0; millisecond <= 23; ++millisecond)
        coalescer.schedule(start + std::chrono::milliseconds{millisecond});
    QVERIFY(!coalescer.consumeIfDue(start + std::chrono::milliseconds{23}));
    QVERIFY(coalescer.consumeIfDue(start + FallbackFrameCoalescer::maximumLatency));
}

void FallbackFrameCoalescerTest::markerPublicationCanCancelFallback()
{
    FallbackFrameCoalescer coalescer;
    const auto start = FallbackFrameCoalescer::TimePoint{};
    coalescer.schedule(start);
    coalescer.cancel();
    QVERIFY(!coalescer.pending());
    QVERIFY(!coalescer.delayUntil(start).has_value());
    QVERIFY(!coalescer.consumeIfDue(start + std::chrono::seconds{1}));
}

QTEST_GUILESS_MAIN(FallbackFrameCoalescerTest)

#include "tst_fallbackframecoalescer.moc"
