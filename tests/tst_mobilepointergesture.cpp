#include "render/MobilePointerGesture.h"

#include <QTest>

using remote::render::MobilePointerGesture;

class MobilePointerGestureTest final : public QObject {
    Q_OBJECT

private slots:
    void singleTouchPressDragRelease();
    void singleTouchTapClicksOnRelease();
    void twoFingerTapBecomesRightClick();
    void twoFingerDragScrollsWithoutClick();
    void cancelReleasesPressedButton();
};

void MobilePointerGestureTest::singleTouchPressDragRelease()
{
    MobilePointerGesture gesture;
    auto actions = gesture.update({QPointF(10, 20)});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::Move);

    actions = gesture.update({QPointF(40, 55)});
    QCOMPARE(actions.size(), 3);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::Move);
    QCOMPARE(actions[1].type, MobilePointerGesture::ActionType::LeftDown);
    QCOMPARE(actions[2].type, MobilePointerGesture::ActionType::Move);
    QCOMPARE(actions[2].position, QPointF(40, 55));

    actions = gesture.update({});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::LeftUp);
    QVERIFY(!gesture.active());
}

void MobilePointerGestureTest::singleTouchTapClicksOnRelease()
{
    MobilePointerGesture gesture;
    auto actions = gesture.update({QPointF(18, 24)});
    QCOMPARE(actions.size(), 1);
    actions = gesture.update({});
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::LeftDown);
    QCOMPARE(actions[1].type, MobilePointerGesture::ActionType::LeftUp);
    QCOMPARE(actions[0].position, QPointF(18, 24));
}

void MobilePointerGestureTest::twoFingerTapBecomesRightClick()
{
    MobilePointerGesture gesture;
    auto actions = gesture.update({QPointF(20, 20)});
    QCOMPARE(actions.size(), 1);

    actions = gesture.update({QPointF(20, 20), QPointF(40, 20)});
    QVERIFY(actions.isEmpty());

    QVERIFY(gesture.update({QPointF(20, 20)}).isEmpty());
    actions = gesture.update({});
    QCOMPARE(actions.size(), 3);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::Move);
    QCOMPARE(actions[1].type, MobilePointerGesture::ActionType::RightDown);
    QCOMPARE(actions[2].type, MobilePointerGesture::ActionType::RightUp);
}

void MobilePointerGestureTest::twoFingerDragScrollsWithoutClick()
{
    MobilePointerGesture downwardGesture;
    QVERIFY(downwardGesture.update({QPointF(10, 10), QPointF(30, 10)}).isEmpty());
    auto actions = downwardGesture.update({QPointF(10, 36), QPointF(30, 36)});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::Wheel);
    QCOMPARE(actions[0].wheelSteps, 1);
    QVERIFY(downwardGesture.update({}).isEmpty());

    MobilePointerGesture upwardGesture;
    QVERIFY(upwardGesture.update({QPointF(10, 36), QPointF(30, 36)}).isEmpty());
    actions = upwardGesture.update({QPointF(10, 10), QPointF(30, 10)});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::Wheel);
    QCOMPARE(actions[0].wheelSteps, -1);
    QVERIFY(upwardGesture.update({}).isEmpty());
}

void MobilePointerGestureTest::cancelReleasesPressedButton()
{
    MobilePointerGesture gesture;
    const auto pressActions = gesture.update({QPointF(5, 7)});
    QCOMPARE(pressActions.size(), 1);
    const auto dragActions = gesture.update({QPointF(20, 22)});
    QCOMPARE(dragActions.size(), 3);
    const auto actions = gesture.cancel();
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions[0].type, MobilePointerGesture::ActionType::LeftUp);
    QVERIFY(!gesture.active());
}

QTEST_GUILESS_MAIN(MobilePointerGestureTest)

#include "tst_mobilepointergesture.moc"
