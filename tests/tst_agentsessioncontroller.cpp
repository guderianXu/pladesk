#include "agent/AgentSessionController.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace remote::agent;

namespace {
QByteArray asBytes(const std::vector<unsigned char> &value) {
    return {reinterpret_cast<const char *>(value.data()), static_cast<qsizetype>(value.size())};
}
QString encoded(const std::vector<unsigned char> &value) {
    return QString::fromLatin1(asBytes(value).toBase64());
}
std::vector<unsigned char> decoded(const QJsonValue &value) {
    const QByteArray bytes = QByteArray::fromBase64(value.toString().toLatin1());
    return {reinterpret_cast<const unsigned char *>(bytes.constData()),
            reinterpret_cast<const unsigned char *>(bytes.constData()) + bytes.size()};
}

class Store final : public AgentCredentialStore {
  public:
    explicit Store(AgentEnrollmentSecret secret) : m_secret(std::move(secret)) {}
    bool isAvailable() const override {
        return true;
    }
    void load(const QString &serverId, quint64 operation) override {
        QMetaObject::invokeMethod(
            this,
            [this, serverId, operation] {
                emit loadFinished(serverId, operation, {AgentVaultStatus::Ok, m_secret, {}});
            },
            Qt::QueuedConnection);
    }
    void save(AgentEnrollmentSecret, quint64) override {}

  private:
    AgentEnrollmentSecret m_secret;
};

class Transport final : public AgentSessionTransport {
  public:
    Transport(AgentPeerRole role, bool autoConnect, bool earlyCandidate,
              bool requireDescriptionBeforeCandidate, QObject *parent)
        : AgentSessionTransport(parent), m_role(role), m_autoConnect(autoConnect),
          m_earlyCandidate(earlyCandidate),
          m_requireDescriptionBeforeCandidate(requireDescriptionBeforeCandidate) {}
    AgentTransport *nativeTransport() const noexcept override {
        return nullptr;
    }
    bool start(const std::vector<AgentIceServer> &) override {
        if (m_role == AgentPeerRole::Controller) {
            if (m_earlyCandidate)
                QMetaObject::invokeMethod(
                    this, [this] { emit localCandidate("candidate:early", "0"); },
                    Qt::QueuedConnection);
            QMetaObject::invokeMethod(
                this, [this] { emit localDescription("offer", "fake-sdp"); }, Qt::QueuedConnection);
        }
        return true;
    }
    bool setRemoteDescription(QString type, QString) override {
        const bool valid =
            (m_role == AgentPeerRole::Controlled && type == "offer") ||
            (m_role == AgentPeerRole::Controller && type == "answer" && m_keyInstalled);
        if (valid)
            m_remoteDescriptionInstalled = true;
        if (m_role == AgentPeerRole::Controlled && type == "offer")
            QMetaObject::invokeMethod(
                this, [this] { emit localDescription("answer", "fake-answer"); },
                Qt::QueuedConnection);
        return valid;
    }
    bool addRemoteCandidate(QString, QString) override {
        if (m_requireDescriptionBeforeCandidate && !m_remoteDescriptionInstalled) {
            emit errorOccurred("candidate added before remote description");
            return false;
        }
        return true;
    }
    bool setSessionKey(QByteArray key) override {
        const bool valid = key.size() == 32;
        key.fill('\0');
        m_keyInstalled = valid;
        if (valid && m_autoConnect)
            QMetaObject::invokeMethod(
                this, [this] { emit stateChanged(AgentTransport::State::Connected); },
                Qt::QueuedConnection);
        return valid;
    }
    void close() override {}
    void simulateDisconnect() { emit stateChanged(AgentTransport::State::Disconnected); }

  private:
    AgentPeerRole m_role;
    bool m_autoConnect = true;
    bool m_earlyCandidate = false;
    bool m_requireDescriptionBeforeCandidate = false;
    bool m_keyInstalled = false;
    bool m_remoteDescriptionInstalled = false;
};

class Backend final : public AgentSessionBackend {
  public:
    Backend(KeyPair controller, KeyPair controlled, bool keys = true, bool incoming = false,
            bool autoConnect = true, bool earlyCandidate = false, bool remoteCandidate = false)
        : m_controller(std::move(controller)), m_controlled(std::move(controlled)), m_keys(keys),
          m_incoming(incoming), m_autoConnect(autoConnect), m_earlyCandidate(earlyCandidate),
          m_remoteCandidate(remoteCandidate) {
        if (m_incoming) {
            AgentSessionHandshake h(KeyPair{m_controller.privateKey, m_controller.publicKey});
            auto offer = h.begin(QString(32, QLatin1Char('a')).toStdString(),
                                 QString(32, QLatin1Char('b')).toStdString(), "fake-sdp");
            m_offer = {{"ephemeralPublicKey", encoded(offer.ephemeralPublicKey)},
                       {"nonce", encoded(offer.nonce)},
                       {"signature", encoded(offer.signature)}};
        }
    }
    void iceConfig(QByteArray, quint64 op) override {
        done(op, {{"iceServers", QJsonArray{QJsonObject{{"urls", QJsonArray{"turn:example"}},
                                                        {"username", "u"},
                                                        {"credential", "c"}}}}});
    }
    void incomingSessions(QByteArray, quint64 op) override {
        if (m_incoming)
            done(op, {{"sessions", QJsonArray{session(false)}}});
    }
    void createSession(QByteArray, QJsonObject body, quint64 op) override {
        m_offer = body;
        done(op, session(false));
    }
    void session(QByteArray, QString, quint64 op) override {
        auto body = session(true);
        for (auto it = m_pollPatch.begin(); it != m_pollPatch.end(); ++it)
            body.insert(it.key(), it.value());
        done(op, std::move(body));
    }
    void answerSession(QByteArray, QString, QJsonObject, quint64 op) override {
        done(op, {});
    }
    void candidates(QByteArray, QString, QJsonObject, quint64 op) override {
        ++candidateCalls;
        done(op, {});
    }
    void cancel(QByteArray, QString, quint64) override {}
    AgentSessionTransport *createTransport(AgentPeerRole role, QObject *parent) override {
        auto *transport =
            new Transport(role, m_autoConnect, m_earlyCandidate, m_remoteCandidate, parent);
        lastTransport = transport;
        ++transportCreations;
        return transport;
    }
    void setPollPatch(QJsonObject patch) {
        m_pollPatch = std::move(patch);
    }
    int candidateCalls = 0;
    int transportCreations = 0;
    QPointer<Transport> lastTransport;

  private:
    void done(quint64 op, QJsonObject body) {
        QMetaObject::invokeMethod(
            this,
            [this, op, body = std::move(body)]() mutable {
                emit requestFinished(op, {200, std::move(body), {}});
            },
            Qt::QueuedConnection);
    }
    QJsonObject session(bool accepted) {
        const QString sid(32, QLatin1Char('c')), controllerId(32, QLatin1Char('a')),
            controlledId(32, QLatin1Char('b'));
        QJsonArray candidates;
        if (m_remoteCandidate)
            candidates.append(QJsonObject{
                {"senderDeviceId", controlledId}, {"candidate", "candidate:remote"}, {"mid", "0"}});
        QJsonObject out{{"id", sid},
                        {"controllerDeviceId", controllerId},
                        {"controlledDeviceId", controlledId},
                        {"state", accepted ? "accepted" : "offered"},
                        {"offerEphemeralKey", m_offer.value("ephemeralPublicKey")},
                        {"offerNonce", m_offer.value("nonce")},
                        {"offerSignature", m_offer.value("signature")},
                        {"offerTransportType", "offer"},
                        {"offerTransportDescription", "fake-sdp"},
                        {"candidates", candidates},
                        {"expiresAt", QDateTime::currentSecsSinceEpoch() + 60}};
        if (m_keys) {
            out.insert("controllerPublicKey", encoded(m_controller.publicKey));
            out.insert("controlledPublicKey", encoded(m_controlled.publicKey));
        }
        if (accepted) {
            AgentSessionHandshake h(KeyPair{m_controlled.privateKey, m_controlled.publicKey});
            SessionOffer offer{decoded(m_offer.value("ephemeralPublicKey")),
                               decoded(m_offer.value("nonce")), decoded(m_offer.value("signature")),
                               "offer", "fake-sdp"};
            auto answer =
                h.accept(sid.toStdString(), controllerId.toStdString(), controlledId.toStdString(),
                         m_controller.publicKey, offer, "fake-answer");
            out.insert("answerEphemeralKey", encoded(answer->answer.ephemeralPublicKey));
            out.insert("answerSignature", encoded(answer->answer.signature));
            out.insert("answerTransportType", "answer");
            out.insert("answerTransportDescription", "fake-answer");
        }
        return out;
    }
    KeyPair m_controller, m_controlled;
    bool m_keys, m_incoming, m_autoConnect, m_earlyCandidate, m_remoteCandidate;
    QJsonObject m_offer, m_pollPatch;
};
} // namespace

class AgentSessionControllerTest final : public QObject {
    Q_OBJECT
  private slots:
    void completesVerifiedControllerHandshake();
    void acceptsIncomingAndDerivesSameKey();
    void rejectsMissingPeerKeys();
    void rejectsChangedControllerPollBinding_data();
    void rejectsChangedControllerPollBinding();
    void rejectsInvalidPeerSignature();
    void doesNotRepeatCompletedHandshakeWhileConnecting();
    void buffersCandidateUntilSessionExists();
    void appliesCandidateOnlyAfterAcceptedAnswer();
    void automaticallyAcceptsIncomingByDefault();
    void canDisableIncomingPollingForDaemonOwnership();
    void yieldsForegroundControlledSessionWhenDaemonBecomesReady();
    void reconnectsControllerAfterTransportLoss();
};

static std::unique_ptr<AgentAccountController> account(Store *store, QSettings *settings,
                                                       AgentApiClient *api) {
    return std::make_unique<AgentAccountController>(api, store, settings);
}

void AgentSessionControllerTest::canDisableIncomingPollingForDaemonOwnership() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('b')),
                 asBytes(controlled.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, true, true);
    AgentSessionController sessions(owner.get(), &backend);
    sessions.setIncomingPollingEnabled(false);
    QVERIFY(!sessions.incomingPollingEnabled());
    QTest::qWait(3200);
    QCOMPARE(sessions.state(), AgentSessionController::Idle);
}

void AgentSessionControllerTest::yieldsForegroundControlledSessionWhenDaemonBecomesReady() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('b')),
                 asBytes(controlled.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, true, true);
    AgentSessionController sessions(owner.get(), &backend);
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connected);
    QCOMPARE(sessions.role(), AgentSessionController::Controlled);

    sessions.setIncomingPollingEnabled(false);

    QCOMPARE(sessions.state(), AgentSessionController::Idle);
    QCOMPARE(sessions.role(), AgentSessionController::None);
    QCOMPARE(sessions.status(), QStringLiteral("后台主机服务已接管被控连接"));
}

void AgentSessionControllerTest::acceptsIncomingAndDerivesSameKey() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('b')),
                 asBytes(controlled.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, true, true);
    AgentSessionController sessions(owner.get(), &backend);
    sessions.setAllowRemoteAccess(false);
    QTRY_COMPARE(sessions.state(), AgentSessionController::IncomingRequest);
    sessions.acceptIncoming();
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connected);
    QCOMPARE(sessions.role(), AgentSessionController::Controlled);
}

void AgentSessionControllerTest::completesVerifiedControllerHandshake() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled);
    AgentSessionController sessions(owner.get(), &backend);
    AgentLocalEnrollment enrollment;
    QTRY_VERIFY(owner->localEnrollment(&enrollment));
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connected);
    QVERIFY(sessions.metaObject()->indexOfProperty("deviceToken") < 0);
    QVERIFY(sessions.metaObject()->indexOfProperty("incomingRequest") >= 0);
    QVERIFY(sessions.metaObject()->indexOfProperty("reconnecting") >= 0);
    QVERIFY(sessions.metaObject()->indexOfProperty("failed") >= 0);
    QVERIFY(owner->metaObject()->indexOfProperty("localEnrolled") >= 0);
    QVERIFY(owner->metaObject()->indexOfProperty("localDeviceId") >= 0);
}

void AgentSessionControllerTest::reconnectsControllerAfterTransportLoss() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled);
    AgentSessionController sessions(owner.get(), &backend);
    QTRY_VERIFY(owner->localEnrolled());
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connected);
    QCOMPARE(backend.transportCreations, 1);
    QVERIFY(backend.lastTransport);
    backend.lastTransport->simulateDisconnect();
    QTRY_COMPARE(sessions.state(), AgentSessionController::Reconnecting);
    QVERIFY(sessions.status().contains(QStringLiteral("1/5")));
    QTRY_COMPARE_WITH_TIMEOUT(sessions.state(), AgentSessionController::Connected, 3'000);
    QCOMPARE(backend.transportCreations, 2);
}

void AgentSessionControllerTest::rejectsMissingPeerKeys() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, false);
    AgentSessionController sessions(owner.get(), &backend);
    QTest::qWait(1);
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Failed);
    QVERIFY(sessions.errorMessage().contains(QStringLiteral("身份公钥")));
}

void AgentSessionControllerTest::rejectsChangedControllerPollBinding_data() {
    QTest::addColumn<QJsonObject>("patch");
    QTest::newRow("session-id") << QJsonObject{{"id", QString(32, QLatin1Char('d'))}};
    QTest::newRow("controller-id")
        << QJsonObject{{"controllerDeviceId", QString(32, QLatin1Char('c'))}};
    QTest::newRow("controlled-id")
        << QJsonObject{{"controlledDeviceId", QString(32, QLatin1Char('d'))}};
    const auto replacement = generateEd25519KeyPair();
    QTest::newRow("controller-key")
        << QJsonObject{{"controllerPublicKey", encoded(replacement.publicKey)}};
    QTest::newRow("controlled-key")
        << QJsonObject{{"controlledPublicKey", encoded(replacement.publicKey)}};
}

void AgentSessionControllerTest::rejectsChangedControllerPollBinding() {
    QFETCH(QJsonObject, patch);
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled);
    backend.setPollPatch(std::move(patch));
    AgentSessionController sessions(owner.get(), &backend);
    QTRY_VERIFY(owner->localEnrolled());
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Failed);
    QVERIFY(sessions.errorMessage().contains(QStringLiteral("身份发生变化")));
}

void AgentSessionControllerTest::rejectsInvalidPeerSignature() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled);
    backend.setPollPatch({{"answerSignature", encoded(std::vector<unsigned char>(64, 0x5a))}});
    AgentSessionController sessions(owner.get(), &backend);
    QTRY_VERIFY(owner->localEnrolled());
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Failed);
    QVERIFY(sessions.errorMessage().contains(QStringLiteral("无法验证远程电脑")));
}

void AgentSessionControllerTest::doesNotRepeatCompletedHandshakeWhileConnecting() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, true, false, false);
    AgentSessionController sessions(owner.get(), &backend);
    QTRY_VERIFY(owner->localEnrolled());
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connecting);
    QTest::qWait(1'250);
    QCOMPARE(sessions.state(), AgentSessionController::Connecting);
    sessions.disconnect();
}

void AgentSessionControllerTest::buffersCandidateUntilSessionExists() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, true, false, true, true);
    AgentSessionController sessions(owner.get(), &backend);
    QTRY_VERIFY(owner->localEnrolled());
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connected);
    QTRY_COMPARE(backend.candidateCalls, 1);
}

void AgentSessionControllerTest::appliesCandidateOnlyAfterAcceptedAnswer() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('a')),
                 asBytes(controller.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, true, false, true, false, true);
    AgentSessionController sessions(owner.get(), &backend);
    QTRY_VERIFY(owner->localEnrolled());
    sessions.connectToDevice(QString(32, QLatin1Char('b')));
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connected);
}

void AgentSessionControllerTest::automaticallyAcceptsIncomingByDefault() {
    const auto controller = generateEd25519KeyPair();
    const auto controlled = generateEd25519KeyPair();
    QTemporaryDir dir;
    QSettings settings(dir.filePath("a.ini"), QSettings::IniFormat);
    settings.setValue("agent/account/serverId", QString(64, QLatin1Char('d')));
    Store store({QString(64, QLatin1Char('d')), QString(32, QLatin1Char('b')),
                 asBytes(controlled.privateKey), QByteArray(32, 't')});
    AgentApiClient api;
    auto owner = account(&store, &settings, &api);
    Backend backend(controller, controlled, true, true);
    AgentSessionController sessions(owner.get(), &backend);
    QVERIFY(sessions.allowRemoteAccess());
    QTRY_COMPARE(sessions.state(), AgentSessionController::Connected);
    QCOMPARE(sessions.role(), AgentSessionController::Controlled);
}

QTEST_MAIN(AgentSessionControllerTest)
#include "tst_agentsessioncontroller.moc"
