#include "core/FramePacer.h"

#include <QTest>

#include <chrono>
#include <cstdint>

using remote::FramePacer;

namespace {

using Action = FramePacer::Action;
using Duration = FramePacer::Duration;
using TimePoint = FramePacer::TimePoint;

constexpr FramePacer::AttemptId attemptOne = 41;
constexpr FramePacer::AttemptId attemptTwo = 42;

void verifyAction(const FramePacer::Decision &decision, const Action expected)
{
    QCOMPARE(static_cast<int>(decision.action), static_cast<int>(expected));
}

} // namespace

class FramePacerTest final : public QObject {
    Q_OBJECT

private slots:
    void periodRoundsUpToSixtyFps();
    void tenThousandFrameBurstHasOnePendingPresentation();
    void neverPresentsAboveMaximumRate();
    void millisecondTimersPreserveFixedCadence();
    void continuousFramesCannotPostponeDeadline();
    void frameAtDeadlineCannotBeStarvedByLateWake();
    void earlyWakeReschedulesWithNewTicket();
    void renewedTicketExpiresOnDirectPresentation();
    void lateWakeDoesNotCatchUp();
    void stopAndNewAttemptIsolateCallbacks();
    void duplicateWakeIsIgnored();
};

void FramePacerTest::periodRoundsUpToSixtyFps()
{
    const Duration period = FramePacer::framePeriod();
    QVERIFY(period > Duration::zero());
    QVERIFY(period * FramePacer::targetFramesPerSecond >= std::chrono::seconds{1});
    QVERIFY((period - Duration{1}) * FramePacer::targetFramesPerSecond
            < std::chrono::seconds{1});
}

void FramePacerTest::tenThousandFrameBurstHasOnePendingPresentation()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint now{};

    verifyAction(pacer.frameAvailable(attemptOne, now), Action::Present);
    const auto scheduled = pacer.frameAvailable(attemptOne, now);
    verifyAction(scheduled, Action::Schedule);
    QVERIFY(scheduled.ticket != 0);
    QCOMPARE(scheduled.delay.count(), FramePacer::framePeriod().count());

    for (int frame = 2; frame < 10'000; ++frame)
        verifyAction(pacer.frameAvailable(attemptOne, now), Action::Ignore);

    // All 9,999 frames after the first collapse into the one pending mailbox
    // presentation represented by the original wake ticket.
    verifyAction(pacer.wake(attemptOne, scheduled.ticket,
                            now + FramePacer::framePeriod()),
                 Action::Present);
    verifyAction(pacer.wake(attemptOne, scheduled.ticket,
                            now + FramePacer::framePeriod()),
                 Action::Ignore);
}

void FramePacerTest::neverPresentsAboveMaximumRate()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint first{};
    const Duration period = FramePacer::framePeriod();
    const Duration oneTick{1};

    verifyAction(pacer.frameAvailable(attemptOne, first), Action::Present);
    const auto scheduled = pacer.frameAvailable(attemptOne, first + period / 2);
    verifyAction(scheduled, Action::Schedule);
    verifyAction(pacer.frameAvailable(attemptOne, first + period - oneTick), Action::Ignore);
    verifyAction(pacer.wake(attemptOne, scheduled.ticket, first + period), Action::Present);

    // A new frame at the exact same instant is pending for the next period,
    // never a second immediate presentation.
    const auto next = pacer.frameAvailable(attemptOne, first + period);
    verifyAction(next, Action::Schedule);
    QCOMPARE(next.delay.count(), period.count());
    verifyAction(pacer.wake(attemptOne, next.ticket, first + period * 2), Action::Present);
}

void FramePacerTest::millisecondTimersPreserveFixedCadence()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    TimePoint now{};

    verifyAction(pacer.frameAvailable(attemptOne, now), Action::Present);
    auto scheduled = pacer.frameAvailable(attemptOne, now);
    verifyAction(scheduled, Action::Schedule);

    // Qt 6.4 QTimer accepts whole milliseconds. Model the integration's
    // ceil-to-milliseconds conversion and verify that fractional deadline
    // phase is retained instead of drifting by 1/3 ms on every frame.
    for (int frame = 0; frame < 60; ++frame) {
        now += std::chrono::ceil<std::chrono::milliseconds>(scheduled.delay);
        verifyAction(pacer.wake(attemptOne, scheduled.ticket, now), Action::Present);
        scheduled = pacer.frameAvailable(attemptOne, now);
        verifyAction(scheduled, Action::Schedule);
    }

    const auto elapsedMilliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
    QVERIFY(elapsedMilliseconds >= std::chrono::milliseconds{1'000});
    QVERIFY(elapsedMilliseconds <= std::chrono::milliseconds{1'002});
}

void FramePacerTest::continuousFramesCannotPostponeDeadline()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint start{};
    const Duration period = FramePacer::framePeriod();

    verifyAction(pacer.frameAvailable(attemptOne, start), Action::Present);
    const auto scheduled = pacer.frameAvailable(attemptOne, start + Duration{1});
    verifyAction(scheduled, Action::Schedule);

    for (int fraction = 2; fraction < 100; ++fraction) {
        verifyAction(pacer.frameAvailable(attemptOne, start + period * fraction / 100),
                     Action::Ignore);
    }

    // The original ticket and original deadline remain valid despite the
    // uninterrupted producer burst, so the latest frame cannot starve.
    verifyAction(pacer.wake(attemptOne, scheduled.ticket, start + period),
                 Action::Present);
}

void FramePacerTest::frameAtDeadlineCannotBeStarvedByLateWake()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint start{};
    const Duration period = FramePacer::framePeriod();

    verifyAction(pacer.frameAvailable(attemptOne, start), Action::Present);
    const auto scheduled = pacer.frameAvailable(attemptOne, start + Duration{1});
    verifyAction(scheduled, Action::Schedule);

    // Even if the event loop has not delivered the timer callback yet, a frame
    // observed at the fixed deadline is immediately eligible for presentation.
    verifyAction(pacer.frameAvailable(attemptOne, start + period), Action::Present);
    verifyAction(pacer.wake(attemptOne, scheduled.ticket, start + period), Action::Ignore);
}

void FramePacerTest::earlyWakeReschedulesWithNewTicket()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint start{};
    const Duration period = FramePacer::framePeriod();

    verifyAction(pacer.frameAvailable(attemptOne, start), Action::Present);
    const auto original = pacer.frameAvailable(attemptOne, start + Duration{1});
    verifyAction(original, Action::Schedule);

    const auto replacement = pacer.wake(attemptOne, original.ticket, start + period / 2);
    verifyAction(replacement, Action::Schedule);
    QVERIFY(replacement.ticket != original.ticket);
    QCOMPARE(replacement.delay.count(), (period - period / 2).count());

    verifyAction(pacer.wake(attemptOne, original.ticket, start + period), Action::Ignore);
    verifyAction(pacer.wake(attemptOne, replacement.ticket, start + period),
                 Action::Present);
}

void FramePacerTest::renewedTicketExpiresOnDirectPresentation()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint start{};
    const auto period = FramePacer::framePeriod();
    verifyAction(pacer.frameAvailable(attemptOne, start), Action::Present);
    const auto first = pacer.frameAvailable(attemptOne, start);
    const auto renewed = pacer.wake(attemptOne, first.ticket, start + period / 2);
    verifyAction(renewed, Action::Schedule);
    verifyAction(pacer.frameAvailable(attemptOne, start + period), Action::Present);

    // Neither stale callback may consume the next pending presentation.
    const auto next = pacer.frameAvailable(attemptOne, start + period);
    verifyAction(next, Action::Schedule);
    const auto deadline = start + period * 2;
    verifyAction(pacer.wake(attemptOne, first.ticket, deadline), Action::Ignore);
    verifyAction(pacer.wake(attemptOne, renewed.ticket, deadline), Action::Ignore);
    verifyAction(pacer.wake(attemptOne, next.ticket, deadline), Action::Present);
}

void FramePacerTest::lateWakeDoesNotCatchUp()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint start{};
    const Duration period = FramePacer::framePeriod();

    verifyAction(pacer.frameAvailable(attemptOne, start), Action::Present);
    const auto scheduled = pacer.frameAvailable(attemptOne, start + Duration{1});
    const TimePoint late = start + period * 8 + period / 2;
    verifyAction(pacer.wake(attemptOne, scheduled.ticket, late), Action::Present);

    // All expired deadlines are skipped by a single presentation. The next
    // decision targets the first future beat, never a catch-up frame in the past.
    const auto next = pacer.frameAvailable(attemptOne, late);
    verifyAction(next, Action::Schedule);
    QCOMPARE(next.delay.count(), (period - period / 2).count());
}

void FramePacerTest::stopAndNewAttemptIsolateCallbacks()
{
    FramePacer pacer;
    const TimePoint start{};
    const Duration period = FramePacer::framePeriod();

    pacer.start(attemptOne);
    verifyAction(pacer.frameAvailable(attemptOne, start), Action::Present);
    const auto oldSchedule = pacer.frameAvailable(attemptOne, start + Duration{1});
    verifyAction(oldSchedule, Action::Schedule);

    pacer.stop();
    verifyAction(pacer.frameAvailable(attemptOne, start + period), Action::Ignore);
    verifyAction(pacer.wake(attemptOne, oldSchedule.ticket, start + period), Action::Ignore);

    pacer.start(attemptTwo);
    verifyAction(pacer.frameAvailable(attemptOne, start + period), Action::Ignore);
    verifyAction(pacer.wake(attemptOne, oldSchedule.ticket, start + period), Action::Ignore);
    verifyAction(pacer.frameAvailable(attemptTwo, start + period), Action::Present);

    // Tickets remain isolating even if a caller restarts an identical attempt
    // identifier: the old timer can never satisfy the new schedule.
    pacer.start(attemptTwo);
    verifyAction(pacer.frameAvailable(attemptTwo, start + period * 2), Action::Present);
    const auto newSchedule =
        pacer.frameAvailable(attemptTwo, start + period * 2 + Duration{1});
    verifyAction(newSchedule, Action::Schedule);
    QVERIFY(newSchedule.ticket != oldSchedule.ticket);
    verifyAction(pacer.wake(attemptTwo, oldSchedule.ticket, start + period * 3),
                 Action::Ignore);
}

void FramePacerTest::duplicateWakeIsIgnored()
{
    FramePacer pacer;
    pacer.start(attemptOne);
    const TimePoint start{};
    const Duration period = FramePacer::framePeriod();

    verifyAction(pacer.frameAvailable(attemptOne, start), Action::Present);
    const auto scheduled = pacer.frameAvailable(attemptOne, start + Duration{1});
    verifyAction(pacer.wake(attemptOne, scheduled.ticket, start + period), Action::Present);
    verifyAction(pacer.wake(attemptOne, scheduled.ticket, start + period), Action::Ignore);
}

QTEST_GUILESS_MAIN(FramePacerTest)

#include "tst_framepacer.moc"
