#include "render/RemoteFrameGeometry.h"

#include <QTest>

using remote::render::fittedFrameRect;
using remote::render::mapToRemotePoint;
using remote::render::mapToRemotePointIfInside;

class RemoteFrameGeometryTest final : public QObject {
    Q_OBJECT

private slots:
    void aspectFitCentersLetterboxedFrame();
    void aspectFitPreservesFractionalViewportGeometry();
    void mapsHoverPosition_data();
    void mapsHoverPosition();
    void hoverTrajectoryIsMonotonic();
    void invalidGeometryIsSafe();
    void rejectsLetterboxInput();
};

void RemoteFrameGeometryTest::aspectFitCentersLetterboxedFrame()
{
    QCOMPARE(fittedFrameRect(QSizeF(1000, 800), QSize(1600, 800)),
             QRectF(0, 150, 1000, 500));
    QCOMPARE(fittedFrameRect(QSizeF(1000, 800), QSize(800, 1600)),
             QRectF(300, 0, 400, 800));
}

void RemoteFrameGeometryTest::aspectFitPreservesFractionalViewportGeometry()
{
    // Wayland/XWayland can report a fractional logical window size when the
    // output scale is 125% or 150%.  Rounding the item size before fitting
    // moves both the rendered image and the input map by a pixel or more.
    const QRectF fitted = fittedFrameRect(QSizeF(1000.5, 800.25), QSize(1600, 800));
    QCOMPARE(fitted, QRectF(0.0, 150.0, 1000.5, 500.25));
}

void RemoteFrameGeometryTest::mapsHoverPosition_data()
{
    QTest::addColumn<QPointF>("localPoint");
    QTest::addColumn<QPoint>("remotePoint");

    // The 1600x800 desktop is rendered at (0, 150, 1000, 500).
    QTest::newRow("top-left") << QPointF(0, 150) << QPoint(0, 0);
    QTest::newRow("center") << QPointF(500, 400) << QPoint(800, 400);
    QTest::newRow("bottom-right") << QPointF(1000, 650) << QPoint(1599, 799);
    QTest::newRow("top-letterbox-clamps") << QPointF(250, 20) << QPoint(400, 0);
    QTest::newRow("bottom-letterbox-clamps") << QPointF(750, 790) << QPoint(1199, 799);
    QTest::newRow("outside-clamps") << QPointF(-20, 900) << QPoint(0, 799);
}

void RemoteFrameGeometryTest::mapsHoverPosition()
{
    QFETCH(QPointF, localPoint);
    QFETCH(QPoint, remotePoint);

    QCOMPARE(mapToRemotePoint(localPoint, QSizeF(1000, 800), QSize(1600, 800)),
             remotePoint);
}

void RemoteFrameGeometryTest::hoverTrajectoryIsMonotonic()
{
    const QList<QPointF> localHoverPositions = {
        {0, 150}, {125, 212.5}, {250, 275}, {500, 400}, {750, 525}, {1000, 650}
    };

    QPoint previous(-1, -1);
    for (const QPointF &localPoint : localHoverPositions) {
        const QPoint current = mapToRemotePoint(
            localPoint, QSizeF(1000, 800), QSize(1600, 800));
        QVERIFY2(current.x() >= previous.x(), "remote hover X moved backwards");
        QVERIFY2(current.y() >= previous.y(), "remote hover Y moved backwards");
        previous = current;
    }

    QCOMPARE(previous, QPoint(1599, 799));
}

void RemoteFrameGeometryTest::invalidGeometryIsSafe()
{
    QVERIFY(fittedFrameRect({}, QSize(1600, 900)).isEmpty());
    QVERIFY(fittedFrameRect(QSizeF(1000, 800), {}).isEmpty());
    QCOMPARE(mapToRemotePoint(QPointF(500, 400), {}, QSize(1600, 900)), QPoint());
    QCOMPARE(mapToRemotePoint(QPointF(500, 400), QSizeF(1000, 800), {}), QPoint());
}

void RemoteFrameGeometryTest::rejectsLetterboxInput()
{
    const QSizeF itemSize(1000, 800);
    const QSize frameSize(1600, 800);
    QVERIFY(!mapToRemotePointIfInside(QPointF(250, 20), itemSize, frameSize));
    QVERIFY(!mapToRemotePointIfInside(QPointF(750, 790), itemSize, frameSize));
    QCOMPARE(mapToRemotePointIfInside(QPointF(500, 400), itemSize, frameSize),
             std::optional<QPoint>(QPoint(800, 400)));
}

QTEST_GUILESS_MAIN(RemoteFrameGeometryTest)

#include "tst_remoteframegeometry.moc"
