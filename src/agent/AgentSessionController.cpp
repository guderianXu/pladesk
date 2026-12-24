#include "agent/AgentSessionController.h"

#include <QJsonArray>

#include <algorithm>

namespace remote::agent {
namespace {
constexpr int IncomingPollMs = 3'000;
constexpr int SessionPollMs = 1'000;
constexpr int OfferTimeoutMs = 120'000;
constexpr int MaximumReconnectAttempts = 5;

int reconnectDelayMs(const int attempt) {
    return qMin(8'000, 500 << qBound(0, attempt - 1, 4));
}

void wipe(QByteArray &value) {
    value.fill('\0');
    value.clear();
    value.squeeze();
}
QByteArray bytes(const std::vector<unsigned char> &value) {
    return {reinterpret_cast<const char *>(value.data()), static_cast<qsizetype>(value.size())};
}

class NativeTransport final : public AgentSessionTransport {
  public:
    NativeTransport(AgentPeerRole role, QObject *parent)
        : AgentSessionTransport(parent), m_transport(new AgentTransport(role, this)) {
        connect(m_transport, &AgentTransport::stateChanged, this,
                &AgentSessionTransport::stateChanged);
        connect(m_transport, &AgentTransport::localDescription, this,
                &AgentSessionTransport::localDescription);
        connect(m_transport, &AgentTransport::localCandidate, this,
                &AgentSessionTransport::localCandidate);
        connect(m_transport, &AgentTransport::errorOccurred, this,
                &AgentSessionTransport::errorOccurred);
    }
    AgentTransport *nativeTransport() const noexcept override {
        return m_transport;
    }
    bool start(const std::vector<AgentIceServer> &ice) override {
        return m_transport->start(ice);
    }
    bool setRemoteDescription(QString t, QString s) override {
        return m_transport->setRemoteDescription(std::move(t), std::move(s));
    }
    bool addRemoteCandidate(QString c, QString m) override {
        return m_transport->addRemoteCandidate(std::move(c), std::move(m));
    }
    bool setSessionKey(QByteArray key) override {
        return m_transport->setSessionKey(std::move(key));
    }
    void close() override {
        m_transport->close();
    }

  private:
    AgentTransport *m_transport;
};

class ApiBackend final : public AgentSessionBackend {
  public:
    ApiBackend(AgentApiClient *api, QObject *parent) : AgentSessionBackend(parent), m_api(api) {
        connect(api, &AgentApiClient::requestFinished, this,
                [this](quint64 id, const QString &, AgentApiResult r) {
                    const auto it = m_requests.find(id);
                    if (it == m_requests.end())
                        return;
                    const quint64 operation = it.value();
                    m_requests.erase(it);
                    emit requestFinished(operation, std::move(r));
                });
    }
    void iceConfig(QByteArray t, quint64 o) override {
        track(m_api->iceConfig(t), o);
    }
    void incomingSessions(QByteArray t, quint64 o) override {
        track(m_api->incomingSessions(t), o);
    }
    void createSession(QByteArray t, QJsonObject b, quint64 o) override {
        track(m_api->createSession(t, b), o);
    }
    void session(QByteArray t, QString id, quint64 o) override {
        track(m_api->session(t, std::move(id)), o);
    }
    void answerSession(QByteArray t, QString id, QJsonObject b, quint64 o) override {
        track(m_api->answerSession(t, std::move(id), b), o);
    }
    void candidates(QByteArray t, QString id, QJsonObject b, quint64 o) override {
        track(m_api->addCandidates(t, std::move(id), b), o);
    }
    void cancel(QByteArray t, QString id, quint64 o) override {
        track(m_api->cancelSession(t, std::move(id)), o);
    }
    AgentSessionTransport *createTransport(AgentPeerRole r, QObject *p) override {
        return new NativeTransport(r, p);
    }

  private:
    void track(quint64 request, quint64 operation) {
        m_requests.insert(request, operation);
    }
    AgentApiClient *m_api;
    QHash<quint64, quint64> m_requests;
};
} // namespace

struct AgentSessionController::ParsedSession {
    QString id, controllerId, controlledId, state, offerType, offerSdp, answerType, answerSdp;
    QByteArray offerKey, nonce, offerSignature, answerKey, answerSignature, controllerKey,
        controlledKey;
    QJsonArray candidates;
};

AgentSessionController::AgentSessionController(AgentAccountController *account,
                                               AgentSessionBackend *backend, QObject *parent)
    : QObject(parent), m_account(account),
      m_backend(backend ? backend
                        : new ApiBackend(account ? account->sessionApiClient() : nullptr, this)) {
    m_pollTimer.setInterval(SessionPollMs);
    connect(&m_pollTimer, &QTimer::timeout, this, &AgentSessionController::pollSession);
    m_incomingTimer.setInterval(IncomingPollMs);
    connect(&m_incomingTimer, &QTimer::timeout, this, &AgentSessionController::pollIncoming);
    m_offerTimeout.setSingleShot(true);
    connect(&m_offerTimeout, &QTimer::timeout, this,
            [this] { fail(QStringLiteral("等待对端响应超时，请确认对方 PlaDesk 正在运行。")); });
    m_reconnectTimer.setSingleShot(true);
    connect(&m_reconnectTimer, &QTimer::timeout, this, [this] {
        if (m_state == Reconnecting && m_role == Controller && validId(m_peerId))
            connectToDevice(m_peerId);
    });
    connect(m_backend, &AgentSessionBackend::requestFinished, this,
            &AgentSessionController::handleResult);
    m_incomingTimer.start();
}
AgentSessionController::~AgentSessionController() {
    teardown(true);
}
AgentSessionController::State AgentSessionController::state() const noexcept {
    return m_state;
}
QString AgentSessionController::status() const {
    return m_status;
}
QString AgentSessionController::errorMessage() const {
    return m_error;
}
bool AgentSessionController::active() const noexcept {
    return m_state != Idle && m_state != Failed;
}
bool AgentSessionController::incomingRequest() const noexcept {
    return m_state == IncomingRequest;
}
bool AgentSessionController::reconnecting() const noexcept {
    return m_state == Reconnecting;
}
bool AgentSessionController::failed() const noexcept {
    return m_state == Failed;
}
QString AgentSessionController::peerDeviceId() const {
    return m_peerId;
}
QString AgentSessionController::peerDeviceName() const {
    return m_peerName;
}
AgentSessionController::Role AgentSessionController::role() const noexcept {
    return m_role;
}
bool AgentSessionController::allowRemoteAccess() const noexcept {
    return m_allowRemoteAccess;
}
void AgentSessionController::setAllowRemoteAccess(bool allowed) {
    if (m_allowRemoteAccess == allowed)
        return;
    m_allowRemoteAccess = allowed;
    emit allowRemoteAccessChanged();
}
void AgentSessionController::setIncomingPollingEnabled(const bool enabled) {
    if (m_incomingPollingEnabled == enabled)
        return;
    m_incomingPollingEnabled = enabled;
    if (enabled) {
        m_incomingTimer.start();
    } else {
        m_incomingTimer.stop();
        // A daemon-ready notification can race with an in-flight incoming poll or
        // with the foreground compatibility receiver accepting an offer. Yield
        // only controlled-side work; an outgoing controller session belongs to
        // the foreground UI and must never be interrupted here.
        if (m_state == IncomingRequest || (m_role == Controlled && active())) {
            teardown(true);
            m_role = None;
            setState(Idle, QStringLiteral("后台主机服务已接管被控连接"));
        }
    }
}
void AgentSessionController::setState(State s, QString status) {
    bool ch = m_state != s;
    m_state = s;
    if (m_status != status) {
        m_status = std::move(status);
        emit statusChanged();
    }
    if (ch)
        emit stateChanged();
}
bool AgentSessionController::credentials() {
    wipe(m_credentials.deviceToken);
    wipe(m_credentials.identityPrivateKey);
    m_credentials = {};
    return m_account && m_account->localEnrollment(&m_credentials);
}
quint64 AgentSessionController::request(Operation operation) {
    const quint64 id = m_nextOperation++;
    m_pending.insert(id, {operation, m_generation});
    return id;
}

void AgentSessionController::connectToDevice(const QString &id) {
    if (!validId(id) || !credentials()) {
        fail(QStringLiteral("当前电脑尚未添加到账户，或目标设备无效。"));
        return;
    }
    ++m_generation;
    m_peerId = id;
    m_peerName = {};
    m_role = Controller;
    if (m_state != Reconnecting) {
        m_reconnectTimer.stop();
        m_retries = 0;
    }
    emit peerChanged();
    setState(Preparing, QStringLiteral("正在准备安全连接"));
    m_backend->iceConfig(m_credentials.deviceToken, request(Operation::Ice));
}
void AgentSessionController::acceptIncoming() {
    acceptIncoming(m_sessionId);
}
void AgentSessionController::rejectIncoming() {
    rejectIncoming(m_sessionId);
}
void AgentSessionController::acceptIncoming(const QString &id) {
    if (m_state != IncomingRequest || id != m_sessionId || !credentials()) {
        fail(QStringLiteral("这条远程访问请求已失效。"));
        return;
    }
    ++m_generation;
    m_role = Controlled;
    setState(Preparing, QStringLiteral("正在准备安全响应"));
    m_backend->iceConfig(m_credentials.deviceToken, request(Operation::Ice));
}
void AgentSessionController::rejectIncoming(const QString &id) {
    if (m_state != IncomingRequest || id != m_sessionId || !credentials())
        return;
    ParsedSession p;
    QString error;
    if (!parseSession(m_incomingBody, &p, &error)) {
        fail(error);
        return;
    }
    try {
        auto h = AgentSessionHandshake::fromPrivateKey(
            {reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()),
             32});
        SessionOffer offer{
            std::vector<unsigned char>(p.offerKey.begin(), p.offerKey.end()),
            std::vector<unsigned char>(p.nonce.begin(), p.nonce.end()),
            std::vector<unsigned char>(p.offerSignature.begin(), p.offerSignature.end()),
            p.offerType.toStdString(), p.offerSdp.toStdString()};
        const auto answer = h.reject(p.id.toStdString(), p.controllerId.toStdString(),
                                     p.controlledId.toStdString(), offer);
        QJsonObject body{{"accepted", false},
                         {"signature", QString::fromLatin1(bytes(answer.signature).toBase64())}};
        m_backend->answerSession(m_credentials.deviceToken, p.id, body, request(Operation::Answer));
    } catch (...) {
        fail(QStringLiteral("无法安全签署拒绝响应。"));
    }
    teardown(false);
}
void AgentSessionController::disconnect() {
    m_reconnectTimer.stop();
    m_retries = 0;
    teardown(true);
    setState(Idle, QStringLiteral("已断开"));
}

bool AgentSessionController::parseIce(const QJsonObject &body, std::vector<AgentIceServer> *out) {
    const auto value = body.value("iceServers");
    if (!value.isArray() || value.toArray().size() > 8)
        return false;
    std::vector<AgentIceServer> parsed;
    for (const auto &v : value.toArray()) {
        if (!v.isObject())
            return false;
        auto o = v.toObject();
        if (!o.value("urls").isArray() || !o.value("username").isString() ||
            !o.value("credential").isString())
            return false;
        AgentIceServer s;
        for (const auto &u : o.value("urls").toArray()) {
            if (!u.isString() || u.toString().isEmpty() || u.toString().size() > 512)
                return false;
            s.urls << u.toString();
        }
        if (s.urls.isEmpty() || o.value("username").toString().size() > 256 ||
            o.value("credential").toString().size() > 512)
            return false;
        s.username = o.value("username").toString();
        s.credential = o.value("credential").toString();
        parsed.push_back(std::move(s));
    }
    *out = std::move(parsed);
    return true;
}
QByteArray AgentSessionController::decodeKey(const QJsonValue &v, int size) {
    if (!v.isString() || v.toString().size() > 128)
        return {};
    auto b = QByteArray::fromBase64(v.toString().toLatin1());
    return b.size() == size ? b : QByteArray{};
}
bool AgentSessionController::validId(QStringView s) noexcept {
    return s.size() == 32 && std::all_of(s.begin(), s.end(), [](QChar c) {
               return c.isDigit() || (c >= 'a' && c <= 'f');
           });
}
bool AgentSessionController::parseSession(const QJsonObject &o, ParsedSession *out,
                                          QString *error) {
    ParsedSession p;
    p.id = o.value("id").toString();
    p.controllerId = o.value("controllerDeviceId").toString();
    p.controlledId = o.value("controlledDeviceId").toString();
    p.state = o.value("state").toString();
    p.offerType = o.value("offerTransportType").toString();
    p.offerSdp = o.value("offerTransportDescription").toString();
    const auto expires = o.value("expiresAt");
    if (!validId(p.id) || !validId(p.controllerId) || !validId(p.controlledId) ||
        p.controllerId == p.controlledId ||
        !(p.state == "offered" || p.state == "accepted" || p.state == "rejected" ||
          p.state == "cancelled") ||
        p.offerType != "offer" || p.offerSdp.isEmpty() || p.offerSdp.size() > 65536 ||
        !o.value("candidates").isArray() ||
        (p.candidates = o.value("candidates").toArray()).size() > 32 || !expires.isDouble() ||
        expires.toInteger() <= QDateTime::currentSecsSinceEpoch()) {
        if (error)
            *error = QStringLiteral("远程会话响应无效或已过期。");
        return false;
    }
    p.offerKey = decodeKey(o.value("offerEphemeralKey"), 32);
    p.nonce = decodeKey(o.value("offerNonce"), 32);
    p.offerSignature = decodeKey(o.value("offerSignature"), 64);
    p.controllerKey = decodeKey(o.value("controllerPublicKey"), 32);
    p.controlledKey = decodeKey(o.value("controlledPublicKey"), 32);
    if (p.offerKey.isEmpty() || p.nonce.isEmpty() || p.offerSignature.isEmpty() ||
        p.controllerKey.isEmpty() || p.controlledKey.isEmpty()) {
        if (error)
            *error = QStringLiteral("服务器未提供验证远程设备所需的完整身份公钥。");
        return false;
    }
    if (p.state == "accepted") {
        p.answerKey = decodeKey(o.value("answerEphemeralKey"), 32);
        p.answerSignature = decodeKey(o.value("answerSignature"), 64);
        p.answerType = o.value("answerTransportType").toString();
        p.answerSdp = o.value("answerTransportDescription").toString();
        if (p.answerKey.isEmpty() || p.answerSignature.isEmpty() || p.answerType != "answer" ||
            p.answerSdp.isEmpty() || p.answerSdp.size() > 65536) {
            if (error)
                *error = QStringLiteral("对端接受的远程会话响应无效。");
            return false;
        }
    }
    for (const auto &v : p.candidates) {
        auto c = v.toObject();
        if (!v.isObject() || !validId(c.value("senderDeviceId").toString()) ||
            !c.value("candidate").isString() || !c.value("mid").isString() ||
            c.value("candidate").toString().size() > 1024 ||
            c.value("mid").toString().size() > 64) {
            if (error)
                *error = QStringLiteral("远程连接候选地址无效。");
            return false;
        }
    }
    *out = std::move(p);
    return true;
}

void AgentSessionController::handleResult(quint64 id, AgentApiResult result) {
    auto it = m_pending.find(id);
    if (it == m_pending.end() || it->generation != m_generation)
        return;
    const Operation operation = it->operation;
    m_pending.erase(it);
    // The ready Agent Host may have taken ownership after this HTTP request was
    // issued. Never let its stale result reactivate the foreground receiver.
    if (operation == Operation::Incoming && !m_incomingPollingEnabled)
        return;
    if (!result.ok()) {
        fail(result.status == 401 ? QStringLiteral("当前电脑的设备凭据已失效，请重新添加。")
             : result.error.isEmpty() ? QStringLiteral("远程会话请求失败。")
                                      : result.error);
        return;
    }
    if (operation == Operation::Ice) {
        if (!parseIce(result.body, &m_ice)) {
            fail(QStringLiteral("服务器返回了无效的网络穿透配置。"));
            return;
        }
        if (m_role == Controller)
            beginController();
        else
            beginControlled();
        return;
    }
    if (operation == Operation::Create) {
        ParsedSession session;
        QString error;
        const auto localPublic = ed25519PublicKey(
            {reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()),
             32});
        if (!parseSession(result.body, &session, &error) ||
            session.controllerId != m_credentials.deviceId || session.controlledId != m_peerId ||
            session.controllerKey != bytes(localPublic)) {
            fail(error.isEmpty() ? QStringLiteral("远程会话身份与当前电脑不匹配。") : error);
            return;
        }
        m_sessionId = session.id;
        m_peerPublicKey = session.controlledKey;
        flushPendingCandidates();
        m_offerTimeout.start(OfferTimeoutMs);
        setState(WaitingForPeer, QStringLiteral("正在等待对端接受"));
        m_pollTimer.start();
        return;
    }
    if (operation == Operation::Poll) {
        ParsedSession session;
        QString error;
        if (!parseSession(result.body, &session, &error)) {
            fail(error);
            return;
        }
        const auto localPublic = ed25519PublicKey(
            {reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()),
             32});
        const bool controllerBinding =
            m_role == Controller && session.controllerId == m_credentials.deviceId &&
            session.controlledId == m_peerId && session.controllerKey == bytes(localPublic) &&
            session.controlledKey == m_peerPublicKey;
        const bool controlledBinding =
            m_role == Controlled && session.controlledId == m_credentials.deviceId &&
            session.controllerId == m_peerId && session.controlledKey == bytes(localPublic) &&
            session.controllerKey == m_peerPublicKey;
        if (session.id != m_sessionId || (!controllerBinding && !controlledBinding)) {
            fail(QStringLiteral("等待期间远程会话身份发生变化，已安全终止连接。"));
            return;
        }
        if (session.state == QStringLiteral("rejected") ||
            session.state == QStringLiteral("cancelled")) {
            fail(QStringLiteral("对端已拒绝或取消远程连接。"));
            return;
        }
        if (m_role == Controlled || session.state != QStringLiteral("accepted") ||
            m_state == Connecting) {
            applyRemoteCandidates(session);
            return;
        }
        if (!m_handshake || !m_transport) {
            fail(QStringLiteral("远程安全握手状态已失效，请重新连接。"));
            return;
        }
        // Every transport call below can synchronously emit errorOccurred, which tears
        // down this session. Guard the generation and pointer before touching either
        // object again. Marking the answer as consumed before the calls also prevents a
        // second in-flight poll from completing the one-shot handshake twice.
        const quint64 acceptedGeneration = m_generation;
        AgentSessionTransport *const acceptedTransport = m_transport;
        setState(Connecting, QStringLiteral("正在验证加密传输"));
        try {
            SessionAnswer answer{
                true,
                std::vector<unsigned char>(session.answerKey.begin(), session.answerKey.end()),
                std::vector<unsigned char>(session.answerSignature.begin(),
                                           session.answerSignature.end()),
                session.answerType.toStdString(), session.answerSdp.toStdString()};
            auto key = m_handshake->complete(
                session.id.toStdString(),
                {reinterpret_cast<const unsigned char *>(session.controlledKey.constData()), 32},
                answer);
            if (!key || key->size() != 32) {
                if (key)
                    clearSecret(*key);
                fail(QStringLiteral("无法验证远程电脑的安全身份，连接已终止。"));
                return;
            }
            const bool keyInstalled = acceptedTransport->setSessionKey(bytes(*key));
            clearSecret(*key);
            if (m_generation != acceptedGeneration || m_transport != acceptedTransport)
                return;
            if (!keyInstalled) {
                if (m_state != Failed)
                    fail(QStringLiteral("无法初始化远程会话的加密通道。"));
                return;
            }
            const bool descriptionInstalled = acceptedTransport->setRemoteDescription(
                QStringLiteral("answer"), session.answerSdp);
            if (m_generation != acceptedGeneration || m_transport != acceptedTransport)
                return;
            if (!descriptionInstalled) {
                if (m_state != Failed)
                    fail(QStringLiteral("无法应用远程电脑的连接响应。"));
                return;
            }
            // libdatachannel requires the remote description before its candidates.
            // Candidate errors are allowed to tear down the session; no state from this
            // stack frame is accessed after a re-entrant teardown.
            applyRemoteCandidates(session);
            if (m_generation != acceptedGeneration || m_transport != acceptedTransport)
                return;
            m_offerTimeout.stop();
        } catch (...) {
            if (m_generation == acceptedGeneration)
                fail(QStringLiteral("远程安全握手失败。"));
        }
        return;
    }
    if (operation == Operation::Incoming) {
        const auto a = result.body.value("sessions");
        if (!a.isArray() || a.toArray().size() > 32) {
            fail(QStringLiteral("收到的远程访问请求列表无效。"));
            return;
        }
        const auto localPublic = ed25519PublicKey(
            {reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()),
             32});
        for (const auto &v : a.toArray()) {
            if (!v.isObject())
                continue;
            ParsedSession p;
            QString e;
            if (!parseSession(v.toObject(), &p, &e) || p.state != "offered" ||
                p.controlledId != m_credentials.deviceId || p.controlledKey != bytes(localPublic))
                continue;
            m_sessionId = p.id;
            m_peerId = p.controllerId;
            m_peerName = p.controllerId;
            m_peerPublicKey = p.controllerKey;
            m_incomingBody = v.toObject();
            emit peerChanged();
            setState(IncomingRequest, QStringLiteral("收到安全远程访问请求"));
            if (m_allowRemoteAccess)
                acceptIncoming(p.id);
            break;
        }
        return;
    }
    if (operation == Operation::Answer) {
        m_offerTimeout.stop();
        if (m_role == Controlled && m_state != Connected) {
            m_pollTimer.start();
            pollSession();
        }
        return;
    }
}

void AgentSessionController::beginController() {
    m_transport = m_backend->createTransport(AgentPeerRole::Controller, this);
    if (!m_transport) {
        fail(QStringLiteral("当前版本不支持 Agent 传输。"));
        return;
    }
    connect(m_transport, &AgentSessionTransport::localDescription, this,
            [this](QString t, QString s) {
                if (m_generation && m_role == Controller && t == "offer")
                    sendOffer(s);
            });
    connect(m_transport, &AgentSessionTransport::localCandidate, this,
            &AgentSessionController::handleCandidate);
    connect(m_transport, &AgentSessionTransport::stateChanged, this,
            &AgentSessionController::handleTransportState);
    connect(m_transport, &AgentSessionTransport::errorOccurred, this,
            [this](const QString &e) { fail(e, true); });
    setState(Offering, QStringLiteral("正在创建安全连接请求"));
    if (!m_transport->start(m_ice)) {
        if (m_state != Failed)
            fail(QStringLiteral("无法启动 Agent 远程传输。"));
    }
}
void AgentSessionController::beginControlled() {
    ParsedSession p;
    QString e;
    if (!parseSession(m_incomingBody, &p, &e)) {
        fail(e);
        return;
    }
    m_transport = m_backend->createTransport(AgentPeerRole::Controlled, this);
    if (!m_transport) {
        fail(QStringLiteral("当前版本不支持 Agent 传输。"));
        return;
    }
    connect(m_transport, &AgentSessionTransport::localDescription, this,
            [this](QString t, QString s) {
                if (m_role == Controlled && t == "answer")
                    sendAnswer(s);
            });
    connect(m_transport, &AgentSessionTransport::localCandidate, this,
            &AgentSessionController::handleCandidate);
    connect(m_transport, &AgentSessionTransport::stateChanged, this,
            &AgentSessionController::handleTransportState);
    connect(m_transport, &AgentSessionTransport::errorOccurred, this,
            [this](const QString &e) { fail(e, true); });
    if (!m_transport->start(m_ice) || !m_transport->setRemoteDescription("offer", p.offerSdp)) {
        if (m_state != Failed)
            fail(QStringLiteral("无法接受对端的 Agent 连接请求。"));
        return;
    }
    applyRemoteCandidates(p);
}
void AgentSessionController::sendOffer(const QString &sdp) {
    try {
        const auto privateKey = std::vector<unsigned char>(
            reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()),
            reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()) +
                32);
        m_handshake = std::make_unique<AgentSessionHandshake>(
            KeyPair{privateKey, ed25519PublicKey(privateKey)});
        auto offer = m_handshake->begin(m_credentials.deviceId.toStdString(),
                                        m_peerId.toStdString(), sdp.toStdString());
        QJsonObject body{
            {QStringLiteral("controlledDeviceId"), m_peerId},
            {QStringLiteral("ephemeralPublicKey"),
             QString::fromLatin1(bytes(offer.ephemeralPublicKey).toBase64())},
            {QStringLiteral("nonce"), QString::fromLatin1(bytes(offer.nonce).toBase64())},
            {QStringLiteral("signature"), QString::fromLatin1(bytes(offer.signature).toBase64())},
            {QStringLiteral("transportType"), QStringLiteral("offer")},
            {QStringLiteral("transportDescription"), sdp},
            {QStringLiteral("candidates"), QJsonArray{}}};
        m_backend->createSession(m_credentials.deviceToken, body, request(Operation::Create));
    } catch (...) {
        fail(QStringLiteral("无法签署 Agent 连接请求。"));
    }
}
void AgentSessionController::sendAnswer(const QString &sdp) {
    ParsedSession p;
    QString e;
    if (!parseSession(m_incomingBody, &p, &e)) {
        fail(e);
        return;
    }
    try {
        const auto privateKey = std::vector<unsigned char>(
            reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()),
            reinterpret_cast<const unsigned char *>(m_credentials.identityPrivateKey.constData()) +
                32);
        m_handshake = std::make_unique<AgentSessionHandshake>(
            KeyPair{privateKey, ed25519PublicKey(privateKey)});
        SessionOffer offer{
            std::vector<unsigned char>(p.offerKey.begin(), p.offerKey.end()),
            std::vector<unsigned char>(p.nonce.begin(), p.nonce.end()),
            std::vector<unsigned char>(p.offerSignature.begin(), p.offerSignature.end()),
            p.offerType.toStdString(), p.offerSdp.toStdString()};
        auto accepted = m_handshake->accept(
            p.id.toStdString(), p.controllerId.toStdString(), p.controlledId.toStdString(),
            {reinterpret_cast<const unsigned char *>(p.controllerKey.constData()), 32}, offer,
            sdp.toStdString());
        if (!accepted || accepted->mediaKey.size() != 32) {
            fail(QStringLiteral("无法验证发起连接电脑的安全身份。"));
            return;
        }
        const bool keyInstalled =
            m_transport && m_transport->setSessionKey(bytes(accepted->mediaKey));
        if (!keyInstalled) {
            clearSecret(accepted->mediaKey);
            if (m_state != Failed)
                fail(QStringLiteral("无法初始化远程会话的加密通道。"));
            return;
        }
        QJsonObject b{{QStringLiteral("accepted"), true},
                      {QStringLiteral("ephemeralPublicKey"),
                       QString::fromLatin1(bytes(accepted->answer.ephemeralPublicKey).toBase64())},
                      {QStringLiteral("signature"),
                       QString::fromLatin1(bytes(accepted->answer.signature).toBase64())},
                      {QStringLiteral("transportType"), QStringLiteral("answer")},
                      {QStringLiteral("transportDescription"), sdp},
                      {QStringLiteral("candidates"), QJsonArray{}}};
        clearSecret(accepted->mediaKey);
        m_backend->answerSession(m_credentials.deviceToken, p.id, b, request(Operation::Answer));
    } catch (...) {
        fail(QStringLiteral("无法签署 Agent 连接响应。"));
    }
}
void AgentSessionController::handleCandidate(QString c, QString mid) {
    if (c.isEmpty() || c.size() > 1024 || mid.size() > 64 || m_sentCandidates.size() >= 32)
        return;
    const QString k = c + QLatin1Char('\n') + mid;
    if (m_sentCandidates.contains(k))
        return;
    m_sentCandidates.insert(k);
    if (m_sessionId.isEmpty()) {
        m_pendingLocalCandidates.append({std::move(c), std::move(mid)});
        return;
    }
    m_backend->candidates(m_credentials.deviceToken, m_sessionId,
                          {{"candidates", QJsonArray{QJsonObject{{"candidate", c}, {"mid", mid}}}}},
                          request(Operation::Candidates));
}
void AgentSessionController::flushPendingCandidates() {
    if (m_sessionId.isEmpty() || m_pendingLocalCandidates.isEmpty())
        return;
    QJsonArray candidates;
    for (const auto &entry : m_pendingLocalCandidates)
        candidates.append(QJsonObject{{"candidate", entry.first}, {"mid", entry.second}});
    m_pendingLocalCandidates.clear();
    m_backend->candidates(m_credentials.deviceToken, m_sessionId, {{"candidates", candidates}},
                          request(Operation::Candidates));
}
void AgentSessionController::applyRemoteCandidates(const ParsedSession &session) {
    const quint64 generation = m_generation;
    for (const auto &value : session.candidates) {
        if (generation != m_generation || !m_transport)
            return;
        const auto candidate = value.toObject();
        if (candidate.value("senderDeviceId").toString() == m_credentials.deviceId)
            continue;
        const QString text = candidate.value("candidate").toString();
        const QString mid = candidate.value("mid").toString();
        const QString key = text + QLatin1Char('\n') + mid;
        if (m_receivedCandidates.size() >= 32 || m_receivedCandidates.contains(key))
            continue;
        m_receivedCandidates.insert(key);
        m_transport->addRemoteCandidate(text, mid);
    }
}
void AgentSessionController::pollSession() {
    if (!m_sessionId.isEmpty())
        m_backend->session(m_credentials.deviceToken, m_sessionId, request(Operation::Poll));
}
void AgentSessionController::pollIncoming() {
    if (!m_incomingPollingEnabled || (m_state != Idle && m_state != Failed) || !credentials())
        return;
    m_backend->incomingSessions(m_credentials.deviceToken, request(Operation::Incoming));
}
void AgentSessionController::handleTransportState(AgentTransport::State s) {
    if (s == AgentTransport::State::Connected) {
        m_reconnectTimer.stop();
        m_retries = 0;
        m_pollTimer.stop();
        m_offerTimeout.stop();
        setState(Connected, QStringLiteral("安全远程连接已建立"));
        emit authenticatedTransportReady(m_transport->nativeTransport(),
                                         m_role == Controller ? AgentPeerRole::Controller
                                                              : AgentPeerRole::Controlled,
                                         m_generation);
    } else if (s == AgentTransport::State::Disconnected || s == AgentTransport::State::Failed) {
        scheduleReconnect(QStringLiteral("安全传输连接已断开。"));
    }
}

void AgentSessionController::scheduleReconnect(QString reason) {
    if (m_state == Reconnecting && m_reconnectTimer.isActive())
        return;
    if (m_role != Controller || !validId(m_peerId) || m_retries >= MaximumReconnectAttempts) {
        fail(m_role == Controlled ? QStringLiteral("被控端传输连接已断开。")
                                  : std::move(reason));
        return;
    }
    ++m_retries;
    const int delay = reconnectDelayMs(m_retries);
    teardown(true);
    setState(Reconnecting,
             QStringLiteral("网络波动，正在重连（%1/%2）…")
                 .arg(m_retries)
                 .arg(MaximumReconnectAttempts));
    m_reconnectTimer.start(delay);
}

void AgentSessionController::fail(QString error, const bool retryable) {
    if (retryable && m_state != Reconnecting && m_role == Controller) {
        scheduleReconnect(std::move(error));
        return;
    }
    m_reconnectTimer.stop();
    m_error = std::move(error);
    emit errorMessageChanged();
    teardown(true);
    setState(Failed, m_error);
}
void AgentSessionController::teardown(bool cancelRemote) {
    ++m_generation;
    m_pollTimer.stop();
    m_offerTimeout.stop();
    m_pending.clear();
    if (cancelRemote && !m_sessionId.isEmpty() && !m_credentials.deviceToken.isEmpty())
        m_backend->cancel(m_credentials.deviceToken, m_sessionId, m_nextOperation++);
    if (m_transport) {
        m_transport->close();
        m_transport->deleteLater();
        m_transport = nullptr;
    }
    if (m_handshake)
        m_handshake->cancel();
    m_handshake.reset();
    wipe(m_credentials.deviceToken);
    wipe(m_credentials.identityPrivateKey);
    wipe(m_peerPublicKey);
    m_sessionId.clear();
    m_sentCandidates.clear();
    m_receivedCandidates.clear();
    m_pendingLocalCandidates.clear();
    m_incomingBody = {};
}
} // namespace remote::agent
