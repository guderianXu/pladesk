#include "rdp/RdpInputQueue.h"
#include <QtTest>

using namespace remote;

class InputQueueTest : public QObject {
    Q_OBJECT
    static constexpr quint16 moveFlag = 0x0800;

private slots:
    void burstNeedsOneWake()
    {
        RdpInputQueue queue;
        RdpInputEvent move;
        move.kind = RdpInputKind::Pointer;
        move.pointerFlags = moveFlag;
        int wakes = 0;
        for (int i = 0; i < 10000; ++i) {
            move.x = i;
            move.y = i + 1;
            wakes += queueRdpInput(queue, move, moveFlag);
        }
        QCOMPARE(wakes, 1);
        QCOMPARE(queue.size(), size_t(1));
        QCOMPARE(queue.front().x, 9999);
        QCOMPARE(queue.front().y, 10000);
        queue.clear();
        QVERIFY(queueRdpInput(queue, move, moveFlag));
    }

    void deferredMovesRespectBoundaries()
    {
        RdpInputQueue queue;
        RdpInputEvent move;
        move.kind = RdpInputKind::Pointer;
        move.pointerFlags = moveFlag;
        appendRdpInput(queue, move, moveFlag);
        move.x = 5;
        appendRdpInput(queue, move, moveFlag);
        auto button = move;
        button.pointerFlags = 0x9000;
        appendRdpInput(queue, button, moveFlag);
        appendRdpInput(queue, move, moveFlag);
        appendRdpInput(queue, {}, moveFlag);
        appendRdpInput(queue, move, moveFlag);
        ++move.attemptId;
        appendRdpInput(queue, move, moveFlag);
        QCOMPARE(queue.size(), size_t(6));
        QCOMPARE(queue[0].x, 5);
        QCOMPARE(queue[1].pointerFlags, button.pointerFlags);
        QCOMPARE(queue[3].kind, RdpInputKind::Key);
        QCOMPARE(queue[5].attemptId, quint64(1));
    }

    void replacePendingLayoutAndClipboard()
    {
        RdpInputQueue queue;
        RdpInputEvent event;
        event.kind = RdpInputKind::Resize;
        QVERIFY(queueRdpInput(queue, event, moveFlag));
        event.width = 1920;
        QVERIFY(!queueRdpInput(queue, event, moveFlag));
        for (auto kind : {RdpInputKind::Focus, RdpInputKind::Clipboard}) {
            event.kind = kind;
            QVERIFY(!queueRdpInput(queue, event, moveFlag));
            QVERIFY(!queueRdpInput(queue, event, moveFlag));
        }
        QCOMPARE(queue.size(), size_t(3));
        QCOMPARE(queue.front().width, 1920u);
    }
};

QTEST_APPLESS_MAIN(InputQueueTest)
#include "tst_rdpinputqueue.moc"
