#include "core/ConnectionRequest.h"

#include <QTest>

using remote::ConnectionRequest;

class ConnectionRequestTest final : public QObject {
    Q_OBJECT

private slots:
    void acceptsWindowsOrUbuntuRdpEndpoint()
    {
        ConnectionRequest request;
        request.host = QStringLiteral("ubuntu-workstation.local");
        request.username = QStringLiteral("demo");
        QVERIFY2(request.isValid(), qPrintable(request.validationError()));
    }

    void rejectsEmptyHost()
    {
        ConnectionRequest request;
        request.username = QStringLiteral("user");
        QVERIFY(!request.isValid());
    }

    void rejectsInvalidPort()
    {
        ConnectionRequest request;
        request.host = QStringLiteral("10.0.0.4");
        request.username = QStringLiteral("user");
        request.port = 0;
        QVERIFY(!request.isValid());
    }

    void rejectsUnsafeResolution()
    {
        ConnectionRequest request;
        request.host = QStringLiteral("10.0.0.4");
        request.username = QStringLiteral("user");
        request.width = 320;
        QVERIFY(!request.isValid());
    }

    void acceptsHighResolutionPresets_data()
    {
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("height");
        QTest::newRow("2k-qhd") << 2560 << 1440;
        QTest::newRow("4k-uhd") << 3840 << 2160;
    }

    void acceptsHighResolutionPresets()
    {
        QFETCH(int, width);
        QFETCH(int, height);
        ConnectionRequest request;
        request.host = QStringLiteral("10.0.0.4");
        request.username = QStringLiteral("user");
        request.width = width;
        request.height = height;
        QVERIFY2(request.isValid(), qPrintable(request.validationError()));
    }

    void acceptsRemoteDisplayScalePresets_data()
    {
        QTest::addColumn<int>("scale");
        for (const int scale : {100, 125, 150, 175, 200, 250, 300})
            QTest::newRow(qPrintable(QString::number(scale))) << scale;
    }

    void acceptsRemoteDisplayScalePresets()
    {
        QFETCH(int, scale);
        ConnectionRequest request;
        request.host = QStringLiteral("10.0.0.4");
        request.username = QStringLiteral("user");
        request.desktopScaleFactor = scale;
        QVERIFY2(request.isValid(), qPrintable(request.validationError()));
    }

    void rejectsRemoteDisplayScaleOutsideProtocolRange()
    {
        ConnectionRequest request;
        request.host = QStringLiteral("10.0.0.4");
        request.username = QStringLiteral("user");
        request.desktopScaleFactor = 99;
        QVERIFY(!request.isValid());
        request.desktopScaleFactor = 501;
        QVERIFY(!request.isValid());
    }

    void normalizesMappedIpv4Port()
    {
        ConnectionRequest request;
        request.host = QStringLiteral("203.0.113.10:8888");
        request.port = 3389;
        request.normalizeEndpoint();
        QCOMPARE(request.host, QStringLiteral("203.0.113.10"));
        QCOMPARE(request.port, quint16(8888));
    }

    void normalizesMappedIpv6Port()
    {
        ConnectionRequest request;
        request.host = QStringLiteral("[2001:db8::42]:3391");
        request.normalizeEndpoint();
        QCOMPARE(request.host, QStringLiteral("2001:db8::42"));
        QCOMPARE(request.port, quint16(3391));
    }

    void preservesUnbracketedIpv6Literal()
    {
        ConnectionRequest request;
        request.host = QStringLiteral("2001:db8::42");
        request.port = 3389;
        request.normalizeEndpoint();
        QCOMPARE(request.host, QStringLiteral("2001:db8::42"));
        QCOMPARE(request.port, quint16(3389));
    }
};

QTEST_MAIN(ConnectionRequestTest)
#include "tst_connectionrequest.moc"
