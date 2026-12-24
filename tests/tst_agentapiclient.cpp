#include "agent/AgentApiClient.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

class AgentApiClientTest : public QObject {
    Q_OBJECT

  private slots:
    void rejectsPlainHttpForRemoteHosts();
    void verifiesStableServerIdentity();
    void sendsBoundedOwnerDeviceManagementRequests();
    void sendsFirstRunBindingRequests();
};

void AgentApiClientTest::rejectsPlainHttpForRemoteHosts() {
    remote::agent::AgentApiClient client;
    QString error;
    QVERIFY(!client.setEndpoint(QUrl(QStringLiteral("http://example.com")), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(client.setEndpoint(QUrl(QStringLiteral("https://example.com")), &error));
    QVERIFY(client.setEndpoint(QUrl(QStringLiteral("http://127.0.0.1:8080")), &error));
    QVERIFY(!client.setEndpoint(QUrl(QStringLiteral("https://user@example.com/path")), &error));
}

void AgentApiClientTest::sendsBoundedOwnerDeviceManagementRequests() {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QList<QByteArray> requests;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, socket, [socket, &requests] {
            const QByteArray request = socket->readAll();
            if (!request.contains("\r\n\r\n"))
                return;
            requests.append(request);
            const QByteArray body = request.startsWith("GET /v1/devices ")
                                        ? QByteArray("{\"devices\":[]}")
                                        : QByteArray("{}");
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: "
                          "close\r\nContent-Length: " + QByteArray::number(body.size()) +
                          "\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });
    remote::agent::AgentApiClient client;
    QVERIFY(client.setEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()))));
    QSignalSpy finished(&client, &remote::agent::AgentApiClient::requestFinished);
    const QByteArray token(32, 't');
    const QString id(32, QLatin1Char('a'));
    client.devices(token);
    client.renameDevice(token, id, QStringLiteral("Desk"));
    client.revokeDevice(token, id);
    client.logout(token);
    QTRY_COMPARE(finished.size(), 4);
    QCOMPARE(requests.size(), 4);
    QByteArray allRequests;
    for (const QByteArray &request : std::as_const(requests))
        allRequests += request;
    QVERIFY(allRequests.contains("GET /v1/devices "));
    QVERIFY(allRequests.contains("PATCH /v1/devices/"));
    QVERIFY(allRequests.contains("\"displayName\":\"Desk\""));
    QVERIFY(allRequests.contains("DELETE /v1/devices/"));
    QVERIFY(allRequests.contains("POST /v1/auth/logout "));
    client.renameDevice(token, QStringLiteral("bad"), QStringLiteral("Desk"));
    QTRY_COMPARE(finished.size(), 5);
    QCOMPARE(requests.size(), 4);
}

void AgentApiClientTest::verifiesStableServerIdentity() {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QString trustedId(64, QLatin1Char('a'));
    QString responseId = trustedId;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, socket, [socket, &responseId] {
            const QByteArray request = socket->readAll();
            if (!request.contains("\r\n\r\n"))
                return;
            const QByteArray body = QByteArray("{\"serverId\":\"") + responseId.toUtf8() +
                                    QByteArray("\",\"protocolVersion\":1}");
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: "
                          "close\r\nContent-Length: " +
                          QByteArray::number(body.size()) + "\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });

    remote::agent::AgentApiClient client;
    QVERIFY(
        client.setEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()))));
    QSignalSpy spy(&client, &remote::agent::AgentApiClient::requestFinished);
    client.probeServer(trustedId);
    QTRY_COMPARE(spy.size(), 1);
    auto result = qvariant_cast<remote::agent::AgentApiResult>(spy.takeFirst().at(2));
    QVERIFY(result.ok());

    responseId = QString(64, QLatin1Char('b'));
    client.probeServer(trustedId);
    QTRY_COMPARE(spy.size(), 1);
    result = qvariant_cast<remote::agent::AgentApiResult>(spy.takeFirst().at(2));
    QCOMPARE(result.status, 495);
    QVERIFY(!result.error.isEmpty());
}

void AgentApiClientTest::sendsFirstRunBindingRequests() {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QList<QByteArray> requests;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, socket, [socket, &requests] {
            const QByteArray request = socket->readAll();
            if (!request.contains("\r\n\r\n"))
                return;
            requests.append(request);
            const QByteArray body = request.startsWith("GET /v1/setup/status ")
                                        ? QByteArray("{\"serverId\":\"") + QByteArray(64, 'a') +
                                              "\",\"initialized\":false,\"setupRequired\":true}"
                                        : QByteArray("{\"accessToken\":\"") + QByteArray(32, 't') +
                                              "\",\"serverId\":\"" + QByteArray(64, 'a') + "\"}";
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: "
                          "close\r\nContent-Length: " + QByteArray::number(body.size()) +
                          "\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });
    remote::agent::AgentApiClient client;
    QVERIFY(client.setEndpoint(
        QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()))));
    QSignalSpy finished(&client, &remote::agent::AgentApiClient::requestFinished);
    client.setupStatus(QString(64, QLatin1Char('a')));
    client.initializeOwner(QStringLiteral("owner"), QStringLiteral("a strong owner password"),
                           QString(64, QLatin1Char('b')));
    QTRY_COMPARE(finished.size(), 2);
    QCOMPARE(requests.size(), 2);
    QVERIFY(requests.at(0).startsWith("GET /v1/setup/status "));
    QVERIFY(requests.at(1).startsWith("POST /v1/setup/owner "));
    QVERIFY(!requests.at(1).contains("Authorization:"));
    for (QByteArray &request : requests)
        request.fill('\0');
}

QTEST_MAIN(AgentApiClientTest)
#include "tst_agentapiclient.moc"
