#include "rdp/ReconnectPolicy.h"

#include <QTest>

#include <chrono>

using namespace std::chrono_literals;

class ReconnectPolicyTest final : public QObject {
    Q_OBJECT

private slots:
    void usesBoundedExponentialBackoff()
    {
        QCOMPARE(remote::ReconnectPolicy::maximumAttempts, std::uint32_t(5));
        QCOMPARE(remote::ReconnectPolicy::delayAfterFailure(0), 1s);
        QCOMPARE(remote::ReconnectPolicy::delayAfterFailure(1), 2s);
        QCOMPARE(remote::ReconnectPolicy::delayAfterFailure(2), 4s);
        QCOMPARE(remote::ReconnectPolicy::delayAfterFailure(3), 8s);
        QCOMPARE(remote::ReconnectPolicy::delayAfterFailure(4), 0ms);
    }

    void capsLargeAttemptIndexesWithoutOverflow()
    {
        QCOMPARE(remote::ReconnectPolicy::delayAfterFailure(UINT32_MAX), 0ms);
    }
};

QTEST_MAIN(ReconnectPolicyTest)

#include "tst_reconnectpolicy.moc"
