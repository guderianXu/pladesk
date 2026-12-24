#include "host/WindowsHostIpc.h"

#include <QtTest>

class WindowsHostIpcTest : public QObject {
    Q_OBJECT

  private slots:
    void acceptsOnlyObservedPeerAndExpectedLaunchBinding();
    void rejectsEveryIdentityMismatchFailClosed();
    void rejectsPidReuseByCreationTimeFailClosed();
    void rejectsUnavailableProcessQueryFailClosed();
};

namespace {

remote::host::WindowsHostExpectedPeer expectedPeer() {
    remote::host::WindowsHostExpectedPeer expected;
    expected.processId = 99;
    expected.sessionId = 7;
    expected.creatorProcessId = 42;
    expected.processCreationTime = 0x123456789ABCDEF0ULL;
    expected.tokenSid = L"S-1-5-21-1-2-3-1001";
    expected.elevated = false;
    expected.nonce[0] = 9;
    return expected;
}

remote::host::WindowsHostPeerIdentity observedPeer() {
    remote::host::WindowsHostPeerIdentity peer;
    peer.processId = 99;
    peer.sessionId = 7;
    peer.processCreationTime = 0x123456789ABCDEF0ULL;
    peer.processIdentityAvailable = true;
    peer.tokenSid = L"S-1-5-21-1-2-3-1001";
    peer.elevated = false;
    return peer;
}

remote::host::WindowsHostDecodedMessage validMessage() {
    const auto expected = expectedPeer();
    remote::host::WindowsHostHello hello;
    hello.role = remote::host::WindowsHostRole::SessionHost;
    hello.processId = 99;
    hello.sessionId = expected.sessionId;
    hello.creatorProcessId = expected.creatorProcessId;
    hello.nonce = expected.nonce;
    return remote::host::WindowsHostProtocol::decode(
        remote::host::WindowsHostProtocol::encodeHello(hello));
}

} // namespace

void WindowsHostIpcTest::acceptsOnlyObservedPeerAndExpectedLaunchBinding() {
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(validMessage(), observedPeer(),
                                                          expectedPeer()),
             remote::host::WindowsHostIpcError::None);
}

void WindowsHostIpcTest::rejectsEveryIdentityMismatchFailClosed() {
    auto message = validMessage();
    auto peer = observedPeer();
    const auto expected = expectedPeer();

    peer.processId = 100;
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(message, peer, expected),
             remote::host::WindowsHostIpcError::PeerIdentityUnavailable);
    peer = observedPeer();
    peer.sessionId = 8;
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(message, peer, expected),
             remote::host::WindowsHostIpcError::SessionIdMismatch);
    message = validMessage();
    peer = observedPeer();
    message.hello->creatorProcessId = 7;
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(message, peer, expected),
             remote::host::WindowsHostIpcError::CreatorMismatch);
    message = validMessage();
    peer = observedPeer();
    peer.tokenSid = L"S-1-5-18";
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(message, peer, expected),
             remote::host::WindowsHostIpcError::TokenSidMismatch);
    peer = observedPeer();
    peer.elevated = true;
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(message, peer, expected),
             remote::host::WindowsHostIpcError::ElevationMismatch);

    message.hello->nonce[0] ^= 1;
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(message, observedPeer(), expected),
             remote::host::WindowsHostIpcError::NonceMismatch);
}

void WindowsHostIpcTest::rejectsPidReuseByCreationTimeFailClosed() {
    auto peer = observedPeer();
    peer.processCreationTime++;
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(validMessage(), peer, expectedPeer()),
             remote::host::WindowsHostIpcError::PeerIdentityUnavailable);
}

void WindowsHostIpcTest::rejectsUnavailableProcessQueryFailClosed() {
    auto peer = observedPeer();
    peer.processIdentityAvailable = false;
    QCOMPARE(remote::host::WindowsHostIpcPolicy::validate(validMessage(), peer, expectedPeer()),
             remote::host::WindowsHostIpcError::PeerIdentityUnavailable);
}

QTEST_MAIN(WindowsHostIpcTest)
#include "tst_windowshostipc.moc"
