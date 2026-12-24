#include "agent/AgentAccountController.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

using namespace remote::agent;

class TestCredentialStore final : public AgentCredentialStore {
  public:
    explicit TestCredentialStore(bool saves = true) : m_saves(saves) {}
    [[nodiscard]] bool isAvailable() const override { return true; }
    void load(const QString &, quint64) override {}
    void save(AgentEnrollmentSecret enrollment, quint64 operationId) override {
        lastSaved = enrollment;
        AgentVaultResult result;
        result.status = m_saves ? AgentVaultStatus::Ok : AgentVaultStatus::Unavailable;
        QMetaObject::invokeMethod(this, [this, enrollment = std::move(enrollment), operationId, result] {
            emit saveFinished(enrollment.serverId, operationId, result);
        }, Qt::QueuedConnection);
    }
    AgentEnrollmentSecret lastSaved;
  private:
    bool m_saves;
};

class LocalAgentServer final : public QObject {
  public:
    explicit LocalAgentServer(bool expireDevices = false, bool setupRequired = false)
        : m_expireDevices(expireDevices), m_setupRequired(setupRequired) {
        QVERIFY(m_server.listen(QHostAddress::LocalHost));
        connect(&m_server, &QTcpServer::newConnection, this, [this] { accept(); });
    }
    [[nodiscard]] QUrl endpoint() const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()));
    }
    QList<QByteArray> requests;
  private:
    void accept() {
        QTcpSocket *socket = m_server.nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
            const QByteArray request = socket->readAll();
            if (!request.contains("\r\n\r\n")) return;
            requests.append(request);
            QByteArray body("{}");
            QByteArray status("200 OK");
            if (request.startsWith("GET /v1/server/info ")) {
                body = QByteArray("{\"serverId\":\"") + QByteArray(64, 'a') +
                       "\",\"protocolVersion\":1}";
            } else if (request.startsWith("GET /v1/setup/status ")) {
                body = QByteArray("{\"serverId\":\"") + QByteArray(64, 'a') +
                       "\",\"initialized\":" + (m_setupRequired ? "false" : "true") +
                       ",\"setupRequired\":" + (m_setupRequired ? "true" : "false") + "}";
            } else if (request.startsWith("POST /v1/setup/owner ")) {
                m_setupRequired = false;
                body = QByteArray("{\"accessToken\":\"") + QByteArray(32, 'o') +
                       "\",\"serverId\":\"" + QByteArray(64, 'a') + "\"}";
                status = "201 Created";
            } else if (request.startsWith("POST /v1/auth/login ")) {
                body = QByteArray("{\"accessToken\":\"") + QByteArray(32, 'o') +
                       "\",\"serverId\":\"" + QByteArray(64, 'a') + "\"}";
            } else if (request.startsWith("GET /v1/devices ")) {
                if (m_expireDevices) {
                    status = "401 Unauthorized";
                } else {
                    body = "{\"devices\":[]}";
                }
            } else if (request.startsWith("POST /v1/devices ")) {
                body = QByteArray("{\"id\":\"") + QByteArray(32, 'b') +
                       "\",\"deviceToken\":\"" + QByteArray(32, 'd') + "\"}";
            }
            socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\n"
                          "Connection: close\r\nContent-Length: " +
                          QByteArray::number(body.size()) + "\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    }
    QTcpServer m_server;
    bool m_expireDevices;
    bool m_setupRequired;
};

class AgentAccountControllerTest final : public QObject {
    Q_OBJECT
  private slots:
    void enrollsOnlyAfterSecureSaveAndDoesNotExposeTokens();
    void vaultFailureDoesNotClaimEnrollment();
    void deviceList401ExpiresOwnerSession();
    void advertisesTruthfulCaptureCapability();
    void firstRunBindingSignsInAndClearsSecrets();
    void keepsHeartbeatAliveWhileSignedIn();
};

static bool containsRequest(const QList<QByteArray> &requests, const QByteArray &prefix) {
    return std::any_of(requests.cbegin(), requests.cend(), [&prefix](const QByteArray &request) {
        return request.startsWith(prefix);
    });
}

void AgentAccountControllerTest::advertisesTruthfulCaptureCapability() {
    using Controller = AgentAccountController;
    QVERIFY(!Controller::capabilitiesForPlatform(QStringLiteral("android"))
                  .value(QStringLiteral("screenCapture")).toBool());
    QVERIFY(Controller::capabilitiesForPlatform(QStringLiteral("android"))
                .value(QStringLiteral("clipboard")).toBool());
#if defined(REMOTE_HAS_FFMPEG_AUDIO)
    constexpr bool opusAudio = true;
#else
    constexpr bool opusAudio = false;
#endif
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("windows"))
                 .value(QStringLiteral("audioCapture")).toBool(), opusAudio);
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("windows"))
                 .value(QStringLiteral("audioPlayback")).toBool(), opusAudio);
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("android"))
                 .value(QStringLiteral("audioPlayback")).toBool(), opusAudio);
    QVERIFY(!Controller::capabilitiesForPlatform(QStringLiteral("android"))
                 .value(QStringLiteral("audioCapture")).toBool());
#if defined(REMOTE_HAS_PIPEWIRE_AUDIO)
    constexpr bool pipeWireAudio = true;
#else
    constexpr bool pipeWireAudio = false;
#endif
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("ubuntu"),
                                                  QStringLiteral("wayland"))
                 .value(QStringLiteral("audioCapture")).toBool(),
             opusAudio && pipeWireAudio);
#if defined(REMOTE_HAS_LIBDATACHANNEL)
    constexpr bool fileTransfer = true;
#else
    constexpr bool fileTransfer = false;
#endif
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("windows"))
                 .value(QStringLiteral("fileTransfer")).toBool(), fileTransfer);
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("ubuntu"), QStringLiteral("wayland"))
                 .value(QStringLiteral("fileTransfer")).toBool(), fileTransfer);
    QVERIFY(!Controller::capabilitiesForPlatform(QStringLiteral("android"))
                 .value(QStringLiteral("fileTransfer")).toBool());
    QVERIFY(!Controller::capabilitiesForPlatform(QStringLiteral("osx"))
                 .value(QStringLiteral("fileTransfer")).toBool());
#if defined(REMOTE_HAS_WAYLAND_PORTAL)
    constexpr bool waylandCapture = true;
#else
    constexpr bool waylandCapture = false;
#endif
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("linux"), QStringLiteral("wayland"))
                 .value(QStringLiteral("screenCapture")).toBool(), waylandCapture);
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("ubuntu"), QStringLiteral("wayland"))
                 .value(QStringLiteral("screenCapture")).toBool(), waylandCapture);
    QCOMPARE(Controller::capabilitiesForPlatform(QStringLiteral("fedora"), QStringLiteral("wayland"))
                 .value(QStringLiteral("screenCapture")).toBool(), waylandCapture);
    QVERIFY(Controller::capabilitiesForPlatform(QStringLiteral("linux"), QStringLiteral("x11"))
                 .value(QStringLiteral("screenCapture")).toBool());
    QVERIFY(Controller::capabilitiesForPlatform(QStringLiteral("windows"))
                 .value(QStringLiteral("screenCapture")).toBool());
    QVERIFY(Controller::capabilitiesForPlatform(QStringLiteral("windows"), QStringLiteral("wayland"))
                 .value(QStringLiteral("screenCapture")).toBool());
    QVERIFY(Controller::capabilitiesForPlatform(QStringLiteral("ubuntu"), QStringLiteral("x11"))
                 .value(QStringLiteral("screenCapture")).toBool());
    Controller instance;
    QVERIFY(instance.metaObject()->indexOfProperty("localScreenCaptureAvailable") >= 0);
    QVERIFY(instance.endpoint().isEmpty());
    QCOMPARE(instance.username(), QStringLiteral("owner"));
}

void AgentAccountControllerTest::keepsHeartbeatAliveWhileSignedIn() {
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const QDateTime expired = now.addSecs(-1);
    const QDateTime active = now.addSecs(45);
    QVERIFY(AgentAccountController::heartbeatShouldContinue(true, true, now, expired));
    QVERIFY(AgentAccountController::heartbeatShouldContinue(true, false, now, active));
    QVERIFY(!AgentAccountController::heartbeatShouldContinue(true, false, now, expired));
    QVERIFY(!AgentAccountController::heartbeatShouldContinue(false, true, now, active));
}

void AgentAccountControllerTest::enrollsOnlyAfterSecureSaveAndDoesNotExposeTokens() {
    LocalAgentServer server;
    TestCredentialStore store;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings settings(dir.filePath(QStringLiteral("agent.ini")), QSettings::IniFormat);
    AgentApiClient api;
    QVERIFY(api.setEndpoint(server.endpoint()));
    AgentAccountController controller(&api, &store, &settings);
    QSignalSpy consumed(&controller, &AgentAccountController::passwordInputConsumed);
    controller.signIn(QStringLiteral("alice"), QStringLiteral("secret"));
    QTRY_VERIFY(controller.signedIn());
    QCOMPARE(consumed.size(), 1);
    controller.addThisComputer(QStringLiteral("Desk"));
    QTRY_COMPARE(controller.state(), AgentAccountController::Ready);
    QCOMPARE(controller.devices()->localDeviceId(), QString(32, QLatin1Char('b')));
    QCOMPARE(store.lastSaved.identityPrivateKey.size(), 32);
    QTRY_VERIFY(containsRequest(server.requests, "POST /v1/device/heartbeat "));
    controller.signOut();
    QTRY_VERIFY(containsRequest(server.requests, "POST /v1/auth/logout "));
    QTRY_VERIFY(containsRequest(server.requests, "POST /v1/device/heartbeat "));
    QVERIFY(controller.metaObject()->indexOfProperty("ownerToken") < 0);
    QVERIFY(controller.metaObject()->indexOfProperty("deviceToken") < 0);
    settings.sync();
    QFile settingsFile(settings.fileName());
    QVERIFY(settingsFile.open(QIODevice::ReadOnly));
    const QByteArray settingsBytes = settingsFile.readAll();
    QVERIFY(!settingsBytes.contains(QByteArray(32, 'o')));
    QVERIFY(!settingsBytes.contains(QByteArray(32, 'd')));
}

void AgentAccountControllerTest::vaultFailureDoesNotClaimEnrollment() {
    LocalAgentServer server;
    TestCredentialStore store(false);
    QTemporaryDir dir;
    QSettings settings(dir.filePath(QStringLiteral("agent.ini")), QSettings::IniFormat);
    AgentApiClient api;
    QVERIFY(api.setEndpoint(server.endpoint()));
    AgentAccountController controller(&api, &store, &settings);
    controller.signIn(QStringLiteral("alice"), QStringLiteral("secret"));
    QTRY_VERIFY(controller.signedIn());
    controller.addThisComputer(QStringLiteral("Desk"));
    QTRY_COMPARE(controller.state(), AgentAccountController::Error);
    QVERIFY(controller.devices()->localDeviceId().isEmpty());
    QVERIFY(!controller.errorMessage().isEmpty());
}

void AgentAccountControllerTest::deviceList401ExpiresOwnerSession() {
    LocalAgentServer server(true);
    TestCredentialStore store;
    QTemporaryDir dir;
    QSettings settings(dir.filePath(QStringLiteral("agent.ini")), QSettings::IniFormat);
    AgentApiClient api;
    QVERIFY(api.setEndpoint(server.endpoint()));
    AgentAccountController controller(&api, &store, &settings);
    controller.signIn(QStringLiteral("alice"), QStringLiteral("secret"));
    QTRY_COMPARE(controller.state(), AgentAccountController::AuthExpired);
    QVERIFY(!controller.signedIn());
    QVERIFY(controller.devices()->stale());
}

void AgentAccountControllerTest::firstRunBindingSignsInAndClearsSecrets() {
    LocalAgentServer server(false, true);
    TestCredentialStore store;
    QTemporaryDir dir;
    QSettings settings(dir.filePath(QStringLiteral("agent.ini")), QSettings::IniFormat);
    AgentApiClient api;
    AgentAccountController controller(&api, &store, &settings);
    QSignalSpy consumed(&controller, &AgentAccountController::setupSecretsConsumed);
    controller.probe(server.endpoint().toString());
    QTRY_VERIFY(controller.setupRequired());
    QCOMPARE(controller.state(), AgentAccountController::SetupRequired);
    controller.bindOwner(QStringLiteral("owner"), QStringLiteral("a strong owner password"),
                         QStringLiteral("a strong owner password"), QString(64, QLatin1Char('c')));
    QTRY_VERIFY(controller.signedIn());
    QVERIFY(!controller.setupRequired());
    QCOMPARE(consumed.size(), 1);
    QVERIFY(containsRequest(server.requests, "GET /v1/setup/status "));
    QVERIFY(containsRequest(server.requests, "POST /v1/setup/owner "));
    settings.sync();
    QFile settingsFile(settings.fileName());
    QVERIFY(settingsFile.open(QIODevice::ReadOnly));
    const QByteArray persisted = settingsFile.readAll();
    QVERIFY(!persisted.contains("a strong owner password"));
    QVERIFY(!persisted.contains(QByteArray(64, 'c')));
    for (QByteArray &request : server.requests)
        request.fill('\0');
}

QTEST_MAIN(AgentAccountControllerTest)
#include "tst_agentaccountcontroller.moc"
