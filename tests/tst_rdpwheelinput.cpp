#include "render/RdpWheelInput.h"

#include <QTest>

extern "C" {
#include <freerdp/input.h>
}

using remote::render::encodeRdpWheelDelta;
using remote::render::RdpWheelAccumulator;

class RdpWheelInputTest final : public QObject {
    Q_OBJECT

private slots:
    void ignoresZeroDelta();
    void encodesPhysicalMouseDetents();
    void preservesHighResolutionDeltas();
    void splitsLargeDeltasWithoutLoss();
    void accumulatesFineMouseDeltas();
    void preservesSmoothTouchpadDeltas();
    void isolatesDevicesAndAxes();
    void directionChangeDropsStaleRemainder();
    void resetDropsPendingRemainders();
};

void RdpWheelInputTest::ignoresZeroDelta()
{
    QVERIFY(encodeRdpWheelDelta(0).isEmpty());
}

void RdpWheelInputTest::encodesPhysicalMouseDetents()
{
    QCOMPARE(encodeRdpWheelDelta(120),
             QList<quint16>{static_cast<quint16>(PTR_FLAGS_WHEEL | 0x78)});
    QCOMPARE(encodeRdpWheelDelta(-120),
             QList<quint16>{static_cast<quint16>(PTR_FLAGS_WHEEL
                                                 | PTR_FLAGS_WHEEL_NEGATIVE | 0x88)});
}

void RdpWheelInputTest::preservesHighResolutionDeltas()
{
    QCOMPARE(encodeRdpWheelDelta(15),
             QList<quint16>{static_cast<quint16>(PTR_FLAGS_WHEEL | 0x0F)});
    QCOMPARE(encodeRdpWheelDelta(-15),
             QList<quint16>{static_cast<quint16>(PTR_FLAGS_WHEEL
                                                 | PTR_FLAGS_WHEEL_NEGATIVE | 0xF1)});
}

void RdpWheelInputTest::splitsLargeDeltasWithoutLoss()
{
    QCOMPARE(encodeRdpWheelDelta(400),
             (QList<quint16>{static_cast<quint16>(PTR_FLAGS_WHEEL | 0xFF),
                              static_cast<quint16>(PTR_FLAGS_WHEEL | 0x91)}));
    QCOMPARE(encodeRdpWheelDelta(-400),
             (QList<quint16>{static_cast<quint16>(PTR_FLAGS_WHEEL
                                                  | PTR_FLAGS_WHEEL_NEGATIVE | 0x01),
                              static_cast<quint16>(PTR_FLAGS_WHEEL
                                                  | PTR_FLAGS_WHEEL_NEGATIVE | 0x6F)}));
}

void RdpWheelInputTest::accumulatesFineMouseDeltas()
{
    RdpWheelAccumulator accumulator;
    for (int index = 0; index < 7; ++index)
        QVERIFY(accumulator.consume(10, 15, false, true).isEmpty());
    QCOMPARE(accumulator.consume(10, 15, false, true),
             encodeRdpWheelDelta(120));

    QVERIFY(accumulator.consume(10, -60, false, true).isEmpty());
    QCOMPARE(accumulator.consume(10, -60, false, true),
             encodeRdpWheelDelta(-120));
}

void RdpWheelInputTest::preservesSmoothTouchpadDeltas()
{
    RdpWheelAccumulator accumulator;
    QCOMPARE(accumulator.consume(20, 15, false, false),
             encodeRdpWheelDelta(15));
    QCOMPARE(accumulator.consume(20, -2, false, false),
             encodeRdpWheelDelta(-2));
}

void RdpWheelInputTest::isolatesDevicesAndAxes()
{
    RdpWheelAccumulator accumulator;
    QVERIFY(accumulator.consume(10, 60, false, true).isEmpty());
    QVERIFY(accumulator.consume(11, 60, false, true).isEmpty());
    QVERIFY(accumulator.consume(10, 60, true, true).isEmpty());

    QCOMPARE(accumulator.consume(10, 60, false, true),
             encodeRdpWheelDelta(120));
    QCOMPARE(accumulator.consume(10, 60, true, true),
             encodeRdpWheelDelta(120, true));
    QCOMPARE(accumulator.consume(11, 60, false, true),
             encodeRdpWheelDelta(120));
}

void RdpWheelInputTest::directionChangeDropsStaleRemainder()
{
    RdpWheelAccumulator accumulator;
    QVERIFY(accumulator.consume(10, 90, false, true).isEmpty());
    QVERIFY(accumulator.consume(10, -60, false, true).isEmpty());
    QCOMPARE(accumulator.consume(10, -60, false, true),
             encodeRdpWheelDelta(-120));
}

void RdpWheelInputTest::resetDropsPendingRemainders()
{
    RdpWheelAccumulator accumulator;
    QVERIFY(accumulator.consume(10, 90, false, true).isEmpty());
    accumulator.reset();
    QVERIFY(accumulator.consume(10, 30, false, true).isEmpty());
    QCOMPARE(accumulator.consume(10, 90, false, true),
             encodeRdpWheelDelta(120));
}

QTEST_GUILESS_MAIN(RdpWheelInputTest)

#include "tst_rdpwheelinput.moc"
