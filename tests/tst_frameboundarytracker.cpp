#include "rdp/FrameBoundaryTracker.h"

#include <QTest>

using remote::FrameBoundaryTracker;

namespace {

using Action = FrameBoundaryTracker::MarkerAction;
using Source = FrameBoundaryTracker::MarkerSource;

} // namespace

class FrameBoundaryTrackerTest final : public QObject {
    Q_OBJECT

private slots:
    void dirtyPaintWithoutMarkersUsesFallback();
    void markerDefersDirtyPaintUntilEnd();
    void endWithoutBeginCanPublish();
    void markerPublishSuppressesSamePaintEnd();
    void failedCallbacksNeverPublishInvalidWork();
    void markerCanSpanMultiplePaints();
    void onePaintCanContainMultipleFrames();
    void mixedNestedMarkersPublishOnlyAtOutermostEnd();
    void resetClearsAllPendingState();
};

void FrameBoundaryTrackerTest::dirtyPaintWithoutMarkersUsesFallback()
{
    FrameBoundaryTracker tracker;

    QVERIFY(!tracker.onEndPaint(true, false));
    QVERIFY(tracker.onEndPaint(true, true));
    QVERIFY(!tracker.onEndPaint(false, true));
}

void FrameBoundaryTrackerTest::markerDefersDirtyPaintUntilEnd()
{
    FrameBoundaryTracker tracker;

    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(tracker.markerActive());
    QVERIFY(!tracker.onEndPaint(true, true));
    QVERIFY(tracker.onMarker(Source::Surface, Action::End, true, false));
    QVERIFY(!tracker.markerActive());

    FrameBoundaryTracker cleanTracker;
    QVERIFY(!cleanTracker.onMarker(Source::AltSec, Action::Begin, true, false));
    QVERIFY(!cleanTracker.onEndPaint(true, false));
    QVERIFY(!cleanTracker.onMarker(Source::AltSec, Action::End, true, false));
}

void FrameBoundaryTrackerTest::endWithoutBeginCanPublish()
{
    FrameBoundaryTracker tracker;

    QVERIFY(tracker.onMarker(Source::Surface, Action::End, true, true));
    QVERIFY(!tracker.onEndPaint(true, true));
    QVERIFY(tracker.onMarker(Source::AltSec, Action::End, true, true));
}

void FrameBoundaryTrackerTest::markerPublishSuppressesSamePaintEnd()
{
    FrameBoundaryTracker tracker;

    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(tracker.onMarker(Source::Surface, Action::End, true, true));
    QVERIFY(!tracker.onEndPaint(true, true));
    QVERIFY(tracker.onEndPaint(true, true));
}

void FrameBoundaryTrackerTest::failedCallbacksNeverPublishInvalidWork()
{
    FrameBoundaryTracker tracker;

    // A failed BEGIN never opens a marker, so the next valid paint remains a
    // normal fallback frame.
    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, false, false));
    QVERIFY(!tracker.markerActive());
    QVERIFY(tracker.onEndPaint(true, true));

    tracker.reset();
    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(!tracker.onEndPaint(false, true));
    QVERIFY(!tracker.onMarker(Source::Surface, Action::End, true, false));

    tracker.reset();
    QVERIFY(!tracker.onMarker(Source::AltSec, Action::Begin, true, false));
    QVERIFY(!tracker.onEndPaint(true, true));
    QVERIFY(!tracker.onMarker(Source::AltSec, Action::End, false, true));
    QVERIFY(!tracker.markerActive());
    QVERIFY(!tracker.onEndPaint(true, false));
    QVERIFY(tracker.onEndPaint(true, true));
}

void FrameBoundaryTrackerTest::markerCanSpanMultiplePaints()
{
    FrameBoundaryTracker tracker;

    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(!tracker.onEndPaint(true, true));
    QVERIFY(!tracker.onEndPaint(true, false));
    QVERIFY(!tracker.onEndPaint(true, true));
    QVERIFY(tracker.onMarker(Source::Surface, Action::End, true, false));
    QVERIFY(!tracker.onEndPaint(true, true));
}

void FrameBoundaryTrackerTest::onePaintCanContainMultipleFrames()
{
    FrameBoundaryTracker tracker;

    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(tracker.onMarker(Source::Surface, Action::End, true, true));
    QVERIFY(!tracker.onMarker(Source::AltSec, Action::Begin, true, false));
    QVERIFY(tracker.onMarker(Source::AltSec, Action::End, true, true));

    // Both complete marker frames are published, while the enclosing paint is
    // consumed only as their shared duplicate fallback.
    QVERIFY(!tracker.onEndPaint(true, true));
}

void FrameBoundaryTrackerTest::mixedNestedMarkersPublishOnlyAtOutermostEnd()
{
    FrameBoundaryTracker tracker;

    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(!tracker.onMarker(Source::AltSec, Action::Begin, true, false));
    QVERIFY(!tracker.onEndPaint(true, true));
    QVERIFY(!tracker.onMarker(Source::Surface, Action::End, true, true));
    QVERIFY(tracker.markerActive());
    QVERIFY(tracker.onMarker(Source::AltSec, Action::End, true, false));
    QVERIFY(!tracker.markerActive());
    QVERIFY(!tracker.onEndPaint(true, true));

    // An END for a source that was never opened must not close the other
    // source's active marker.
    tracker.reset();
    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(!tracker.onMarker(Source::AltSec, Action::End, true, true));
    QVERIFY(tracker.markerActive());
    QVERIFY(tracker.onMarker(Source::Surface, Action::End, true, false));
}

void FrameBoundaryTrackerTest::resetClearsAllPendingState()
{
    FrameBoundaryTracker tracker;

    QVERIFY(!tracker.onMarker(Source::Surface, Action::Begin, true, false));
    QVERIFY(!tracker.onEndPaint(true, true));
    tracker.reset();

    QVERIFY(!tracker.markerActive());
    QVERIFY(!tracker.onEndPaint(true, false));

    QVERIFY(tracker.onMarker(Source::Surface, Action::End, true, true));
    tracker.reset();
    QVERIFY(tracker.onEndPaint(true, true));
}

QTEST_GUILESS_MAIN(FrameBoundaryTrackerTest)

#include "tst_frameboundarytracker.moc"
