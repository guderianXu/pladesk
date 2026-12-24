#include "host/WindowsHostProtocol.h"

#include <QtTest>

class WindowsHostProtocolTest : public QObject {
    Q_OBJECT

  private slots:
    void roundTripsBoundedHello();
    void rejectsBadHeadersLengthsAndUnknownTypes();
    void rejectsInvalidIdentityFields();
};

void WindowsHostProtocolTest::roundTripsBoundedHello() {
    remote::host::WindowsHostHello hello;
    hello.role = remote::host::WindowsHostRole::SessionHost;
    hello.processId = 1234;
    hello.sessionId = 7;
    hello.creatorProcessId = 4321;
    hello.nonce[0] = 1;
    const auto packet = remote::host::WindowsHostProtocol::encodeHello(hello);
    QCOMPARE(packet.size(), remote::host::WindowsHostProtocol::HeaderSize +
                                remote::host::WindowsHostProtocol::HelloPayloadSize);
    const auto decoded = remote::host::WindowsHostProtocol::decode(packet);
    QVERIFY(decoded.valid());
    QVERIFY(decoded.hello);
    QCOMPARE(decoded.hello->role, hello.role);
    QCOMPARE(decoded.hello->processId, hello.processId);
    QCOMPARE(decoded.hello->sessionId, hello.sessionId);
    QCOMPARE(decoded.hello->creatorProcessId, hello.creatorProcessId);
    QCOMPARE(decoded.hello->nonce, hello.nonce);
}

void WindowsHostProtocolTest::rejectsBadHeadersLengthsAndUnknownTypes() {
    remote::host::WindowsHostHello hello;
    hello.processId = 1;
    hello.creatorProcessId = 2;
    hello.nonce[0] = 1;
    auto packet = remote::host::WindowsHostProtocol::encodeHello(hello);

    packet[0] = 0;
    QCOMPARE(remote::host::WindowsHostProtocol::decode(packet).error,
             remote::host::WindowsHostProtocolError::InvalidMagic);
    packet = remote::host::WindowsHostProtocol::encodeHello(hello);
    packet[4] = 2;
    QCOMPARE(remote::host::WindowsHostProtocol::decode(packet).error,
             remote::host::WindowsHostProtocolError::UnsupportedVersion);
    packet = remote::host::WindowsHostProtocol::encodeHello(hello);
    packet[6] = 99;
    QCOMPARE(remote::host::WindowsHostProtocol::decode(packet).error,
             remote::host::WindowsHostProtocolError::UnknownMessageType);
    packet = remote::host::WindowsHostProtocol::encodeHello(hello);
    packet[8] = 0xff;
    packet[9] = 0x1f;
    QCOMPARE(remote::host::WindowsHostProtocol::decode(packet).error,
             remote::host::WindowsHostProtocolError::PayloadTooLarge);
    packet = remote::host::WindowsHostProtocol::encodeHello(hello);
    packet.pop_back();
    QCOMPARE(remote::host::WindowsHostProtocol::decode(packet).error,
             remote::host::WindowsHostProtocolError::LengthMismatch);
}

void WindowsHostProtocolTest::rejectsInvalidIdentityFields() {
    remote::host::WindowsHostHello hello;
    hello.processId = 1;
    QVERIFY(remote::host::WindowsHostProtocol::encodeHello(hello).empty());
    hello.nonce[0] = 1;
    hello.processId = 0;
    QVERIFY(remote::host::WindowsHostProtocol::encodeHello(hello).empty());
    hello.processId = 1;
    hello.creatorProcessId = 0;
    QVERIFY(remote::host::WindowsHostProtocol::encodeHello(hello).empty());
}

QTEST_MAIN(WindowsHostProtocolTest)
#include "tst_windowshostprotocol.moc"
