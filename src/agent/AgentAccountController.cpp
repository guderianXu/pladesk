#include "agent/AgentAccountController.h"

#include "agent/AgentGamepadBackend.h"
#include "agent/AgentSessionHandshake.h"

#include <QJsonArray>
#include <QSettings>
#include <QSysInfo>

#include <algorithm>

namespace remote::agent {
namespace {

constexpr auto RefreshIntervalMs = 15'000;
constexpr auto HeartbeatIntervalMs = 20'000;
constexpr auto HeartbeatLeaseMs = 45'000;
constexpr auto DefaultOwnerUsername = "owner";

void wipe(QByteArray &value) {
    value.fill('\0');
    value.clear();
    value.squeeze();
}

class VaultCredentialStore final : public AgentCredentialStore {
  public:
    explicit VaultCredentialStore(QObject *parent) : AgentCredentialStore(parent), m_vault(this) {
        connect(&m_vault, &AgentIdentityVault::loadFinished, this,
                &AgentCredentialStore::loadFinished);
        connect(&m_vault, &AgentIdentityVault::saveFinished, this,
                &AgentCredentialStore::saveFinished);
    }
    [[nodiscard]] bool isAvailable() const override {
        return m_vault.isAvailable();
    }
    void load(const QString &serverId, const quint64 operationId) override {
        m_vault.load(serverId, operationId);
    }
    void save(AgentEnrollmentSecret enrollment, const quint64 operationId) override {
        m_vault.save(std::move(enrollment), operationId);
    }

  private:
    AgentIdentityVault m_vault;
};

QString settingKey(const QStringView suffix) {
    return QStringLiteral("agent/account/") + suffix.toString();
}

} // namespace

AgentAccountController::AgentAccountController(AgentApiClient *api,
                                               AgentCredentialStore *credentialStore,
                                               QSettings *settings, QObject *parent)
    : QObject(parent), m_api(api != nullptr ? api : new AgentApiClient(this)),
      m_credentialStore(credentialStore != nullptr ? credentialStore
                                                   : new VaultCredentialStore(this)),
      m_settings(settings != nullptr ? settings : new QSettings(this)), m_devices(this) {
    m_endpoint = m_api->endpoint().toString(QUrl::RemovePassword);
    m_username =
        m_settings->value(settingKey(u"username"), QString::fromLatin1(DefaultOwnerUsername))
            .toString();
    m_serverId = m_settings->value(settingKey(u"serverId")).toString();
    if (!m_serverId.isEmpty() && !validServerId(m_serverId))
        m_serverId.clear();
    QString endpointError;
    if (!m_endpoint.isEmpty() && !m_api->setEndpoint(QUrl(m_endpoint), &endpointError))
        m_endpoint.clear();
    connect(m_api, &AgentApiClient::requestFinished, this,
            &AgentAccountController::handleApiFinished);
    connect(m_credentialStore, &AgentCredentialStore::loadFinished, this,
            &AgentAccountController::handleVaultLoad);
    connect(m_credentialStore, &AgentCredentialStore::saveFinished, this,
            &AgentAccountController::handleVaultSave);
    m_refreshTimer.setInterval(RefreshIntervalMs);
    connect(&m_refreshTimer, &QTimer::timeout, this, &AgentAccountController::refreshDevices);
    m_heartbeatTimer.setInterval(HeartbeatIntervalMs);
    connect(&m_heartbeatTimer, &QTimer::timeout, this, &AgentAccountController::sendHeartbeat);
    if (validServerId(m_serverId) && m_credentialStore->isAvailable())
        m_credentialStore->load(m_serverId, m_nextVaultOperation++);
}

AgentAccountController::~AgentAccountController() {
    wipe(m_ownerToken);
    wipe(m_deviceToken);
    wipe(m_devicePrivateKey);
    if (m_pendingEnrollment)
        wipe(m_pendingEnrollment->privateKey);
}

AgentAccountController::State AgentAccountController::state() const noexcept {
    return m_state;
}
QString AgentAccountController::endpoint() const {
    return m_endpoint;
}
QString AgentAccountController::username() const {
    return m_username;
}
QString AgentAccountController::serverId() const {
    return m_serverId;
}
QString AgentAccountController::errorMessage() const {
    return m_errorMessage;
}
bool AgentAccountController::signedIn() const noexcept {
    return !m_ownerToken.isEmpty();
}
bool AgentAccountController::busy() const noexcept {
    return m_state == Probing || m_state == BindingOwner || m_state == SigningIn ||
           m_state == Enrolling;
}
bool AgentAccountController::setupRequired() const noexcept {
    return m_setupRequired;
}
bool AgentAccountController::canRefresh() const noexcept {
    return signedIn() && !busy();
}
bool AgentAccountController::canAddThisComputer() const noexcept {
    return signedIn() && !busy();
}
bool AgentAccountController::localEnrolled() const noexcept {
    return validDeviceId(m_devices.localDeviceId()) && validToken(m_deviceToken) &&
           m_devicePrivateKey.size() == 32;
}
QString AgentAccountController::localDeviceId() const {
    return m_devices.localDeviceId();
}
bool AgentAccountController::localScreenCaptureAvailable() const {
    return capabilitiesForPlatform(platformName(), platformSessionType())
        .value(QStringLiteral("screenCapture"))
        .toBool();
}
AgentDeviceModel *AgentAccountController::devices() noexcept {
    return &m_devices;
}

bool AgentAccountController::localEnrollment(AgentLocalEnrollment *enrollment) const {
    if (enrollment == nullptr || !validServerId(m_serverId) ||
        !validDeviceId(m_devices.localDeviceId()) || !validToken(m_deviceToken) ||
        m_devicePrivateKey.size() != 32)
        return false;
    enrollment->serverId = m_serverId;
    enrollment->deviceId = m_devices.localDeviceId();
    enrollment->deviceToken = m_deviceToken;
    enrollment->identityPrivateKey = m_devicePrivateKey;
    return true;
}

AgentApiClient *AgentAccountController::sessionApiClient() const noexcept {
    return m_api;
}

void AgentAccountController::setPersistentDeviceHost(const bool persistent) {
    if (m_persistentDeviceHost == persistent)
        return;
    m_persistentDeviceHost = persistent;
    if (persistent && validToken(m_deviceToken))
        startHeartbeatLease();
}

void AgentAccountController::probe(const QString &endpoint) {
    QString error;
    if (!m_api->setEndpoint(QUrl(endpoint.trimmed()), &error)) {
        setError(std::move(error));
        return;
    }
    ++m_generation;
    setSetupRequired(false);
    m_endpoint = m_api->endpoint().toString(QUrl::RemovePassword);
    emit endpointChanged();
    m_devices.setStale(true);
    setState(Probing);
    track(m_api->probeServer(m_serverId), Request::Probe);
}

void AgentAccountController::signIn(const QString &username, QString password) {
    if (m_api->endpoint().isEmpty()) {
        password.fill(QChar{});
        emit passwordInputConsumed();
        setError(QStringLiteral("账户服务尚未就绪，请稍后重试。"));
        return;
    }
    if (m_setupRequired) {
        password.fill(QChar{});
        emit passwordInputConsumed();
        setError(QStringLiteral("服务器尚未初始化账户。"));
        return;
    }
    if (username.trimmed().isEmpty() || username.size() > 128 || password.isEmpty()) {
        password.fill(QChar{});
        emit passwordInputConsumed();
        setError(QStringLiteral("请输入账户和密码。"));
        return;
    }
    ++m_generation;
    clearOwnerToken();
    m_username = username.trimmed();
    emit usernameChanged();
    setState(SigningIn);
    track(m_api->login(m_username, std::move(password)), Request::Login);
    password.fill(QChar{});
    emit passwordInputConsumed();
}

void AgentAccountController::bindOwner(const QString &username, QString password,
                                       QString passwordConfirmation, QString setupCode) {
    const auto clearInputs = [&] {
        password.fill(QChar{});
        passwordConfirmation.fill(QChar{});
        setupCode.fill(QChar{});
        emit setupSecretsConsumed();
    };
    if (m_api->endpoint().isEmpty() || !m_setupRequired) {
        clearInputs();
        setError(QStringLiteral("请先验证尚未初始化的账户服务器。"));
        return;
    }
    const QString normalizedUsername = username.trimmed();
    setupCode = setupCode.trimmed();
    if (normalizedUsername.size() < 3 || normalizedUsername.size() > 64 || password.size() < 11 ||
        password.size() > 1024 || password != passwordConfirmation || setupCode.size() != 64) {
        clearInputs();
        setError(QStringLiteral("账户名应为 3–64 个字符，两次密码必须一致且不少于 11 个字符，"
                                "并填写 64 位一次性初始化码。"));
        return;
    }
    ++m_generation;
    clearOwnerToken();
    m_username = normalizedUsername;
    emit usernameChanged();
    setState(BindingOwner);
    track(m_api->initializeOwner(m_username, std::move(password), std::move(setupCode)),
          Request::SetupOwner);
    clearInputs();
}

void AgentAccountController::signOut() {
    const QByteArray token = m_ownerToken;
    ++m_generation;
    m_pendingRequests.clear();
    m_refreshTimer.stop();
    clearOwnerToken();
    m_devices.setLoading(false);
    m_devices.setStale(true);
    setState(SignedOut);
    // Device credentials are independent of the owner session. A short existing lease remains
    // active so this computer does not incorrectly disappear when its owner signs out.
    sendHeartbeat();
    if (!token.isEmpty())
        m_api->logout(token);
}

void AgentAccountController::refresh() {
    if (!signedIn() || busy())
        return;
    refreshDevices();
}

void AgentAccountController::addThisComputer(const QString &displayName) {
    if (!canAddThisComputer() || !validDisplayName(displayName)) {
        setError(QStringLiteral("请输入有效的电脑名称。"));
        return;
    }
    auto handshake = AgentSessionHandshake::generate();
    const auto privateKey = handshake.exportIdentityPrivateKey();
    const auto publicKey = handshake.identityPublicKey();
    if (privateKey.size() != 32 || publicKey.size() != 32) {
        setError(QStringLiteral("无法为当前电脑生成安全身份。"));
        return;
    }
    PendingEnrollment pending;
    pending.privateKey = QByteArray(reinterpret_cast<const char *>(privateKey.data()),
                                    static_cast<qsizetype>(privateKey.size()));
    pending.displayName = displayName;
    pending.generation = ++m_generation;
    m_pendingEnrollment = std::move(pending);
    const QByteArray publicKeyBase64(reinterpret_cast<const char *>(publicKey.data()),
                                     static_cast<qsizetype>(publicKey.size()));
    QJsonObject device{
        {QStringLiteral("displayName"), displayName},
        {QStringLiteral("platform"), platformName()},
        {QStringLiteral("protocolVersion"), 1},
        {QStringLiteral("publicKey"), QString::fromLatin1(publicKeyBase64.toBase64())},
        {QStringLiteral("capabilities"), currentCapabilities()}};
    setState(Enrolling);
    track(m_api->enroll(m_ownerToken, device), Request::Enroll);
}

void AgentAccountController::renameDevice(const QString &deviceId, const QString &displayName) {
    if (!canRefresh() || !validDeviceId(deviceId) || !validDisplayName(displayName)) {
        setError(QStringLiteral("电脑名称无效。"));
        return;
    }
    track(m_api->renameDevice(m_ownerToken, deviceId, displayName), Request::Rename);
}

void AgentAccountController::revokeDevice(const QString &deviceId) {
    if (!canRefresh() || !validDeviceId(deviceId)) {
        setError(QStringLiteral("电脑标识无效。"));
        return;
    }
    track(m_api->revokeDevice(m_ownerToken, deviceId), Request::Revoke);
}

void AgentAccountController::setState(const State value) {
    if (m_state == value)
        return;
    m_state = value;
    emit stateChanged();
}

void AgentAccountController::setSetupRequired(const bool required) {
    if (m_setupRequired == required)
        return;
    m_setupRequired = required;
    emit setupRequiredChanged();
}

void AgentAccountController::setError(QString message) {
    if (m_errorMessage != message) {
        m_errorMessage = std::move(message);
        emit errorMessageChanged();
    }
    setState(Error);
}

void AgentAccountController::clearOwnerToken() {
    wipe(m_ownerToken);
}

void AgentAccountController::persistPublicSettings() {
    m_settings->setValue(settingKey(u"endpoint"), m_endpoint);
    m_settings->setValue(settingKey(u"serverId"), m_serverId);
    m_settings->setValue(settingKey(u"username"), m_username);
    m_settings->sync();
}

void AgentAccountController::handleApiFinished(const quint64 requestId, const QString &,
                                               AgentApiResult result) {
    const auto it = m_pendingRequests.find(requestId);
    if (it == m_pendingRequests.end())
        return;
    const PendingRequest pending = it.value();
    m_pendingRequests.erase(it);
    if (!current(pending))
        return;
    if (result.status == 401 && pending.kind != Request::Login &&
        pending.kind != Request::SetupOwner) {
        expireAuthentication();
        return;
    }
    if (!result.ok()) {
        if (pending.kind == Request::Refresh)
            m_devices.setLoading(false);
        setError(result.error.isEmpty() ? QStringLiteral("账户服务器请求失败。") : result.error);
        return;
    }
    switch (pending.kind) {
    case Request::Probe: {
        const QString serverId = result.body.value(QStringLiteral("serverId")).toString();
        if (!validServerId(serverId)) {
            setError(QStringLiteral("账户服务器返回了无效身份。"));
            return;
        }
        if (m_serverId != serverId) {
            m_serverId = serverId;
            emit serverIdChanged();
        }
        persistPublicSettings();
        track(m_api->setupStatus(m_serverId), Request::SetupStatus);
        break;
    }
    case Request::SetupStatus: {
        const QString serverId = result.body.value(QStringLiteral("serverId")).toString();
        const auto initializedValue = result.body.value(QStringLiteral("initialized"));
        const auto requiredValue = result.body.value(QStringLiteral("setupRequired"));
        if (serverId != m_serverId || !initializedValue.isBool() || !requiredValue.isBool() ||
            initializedValue.toBool() == requiredValue.toBool()) {
            setError(QStringLiteral("账户服务器返回了无效的初始化状态。"));
            return;
        }
        setSetupRequired(requiredValue.toBool());
        if (m_credentialStore->isAvailable())
            m_credentialStore->load(m_serverId, m_nextVaultOperation++);
        setState(m_setupRequired ? SetupRequired : SignedOut);
        break;
    }
    case Request::SetupOwner:
        setSetupRequired(false);
        handleSuccessfulLogin(result);
        break;
    case Request::Login:
        handleSuccessfulLogin(result);
        break;
    case Request::Refresh: {
        QString error;
        m_devices.setLoading(false);
        if (!m_devices.replaceFromServerJson(result.body, &error)) {
            m_devices.setStale(true);
            setError(std::move(error));
        }
        break;
    }
    case Request::Enroll: {
        const QString deviceId = result.body.value(QStringLiteral("id")).toString();
        QByteArray token = result.body.value(QStringLiteral("deviceToken")).toString().toUtf8();
        if (!m_pendingEnrollment || !validDeviceId(deviceId) || !validToken(token)) {
            wipe(token);
            setError(QStringLiteral("账户服务器返回了无效的设备凭据。"));
            return;
        }
        AgentEnrollmentSecret secret{m_serverId, deviceId, m_pendingEnrollment->privateKey, token};
        m_pendingEnrollment->deviceId = deviceId;
        m_pendingEnrollment->deviceToken = std::move(token);
        m_pendingEnrollmentVaultOperation = m_nextVaultOperation++;
        m_credentialStore->save(std::move(secret), m_pendingEnrollmentVaultOperation);
        break;
    }
    case Request::Rename:
    case Request::Revoke:
        refreshDevices();
        break;
    case Request::Logout:
    case Request::Heartbeat:
        break;
    }
}

void AgentAccountController::handleVaultLoad(const QString &serverId, const quint64 operationId,
                                             AgentVaultResult result) {
    Q_UNUSED(operationId);
    if (serverId != m_serverId || !result.ok() || !validDeviceId(result.enrollment.deviceId) ||
        result.enrollment.identityPrivateKey.size() != 32 ||
        !validToken(result.enrollment.deviceToken))
        return;
    wipe(m_devicePrivateKey);
    wipe(m_deviceToken);
    m_devicePrivateKey = std::move(result.enrollment.identityPrivateKey);
    m_deviceToken = std::move(result.enrollment.deviceToken);
    m_devices.setLocalDeviceId(result.enrollment.deviceId);
    emit localEnrollmentChanged();
    startHeartbeatLease();
}

void AgentAccountController::handleVaultSave(const QString &serverId, const quint64 operationId,
                                             AgentVaultResult result) {
    if (operationId != m_pendingEnrollmentVaultOperation || !m_pendingEnrollment ||
        serverId != m_serverId || m_pendingEnrollment->generation != m_generation) {
        return;
    }
    m_pendingEnrollmentVaultOperation = 0;
    if (!result.ok()) {
        wipe(m_pendingEnrollment->privateKey);
        wipe(m_pendingEnrollment->deviceToken);
        m_pendingEnrollment.reset();
        setError(QStringLiteral("无法安全保存当前电脑的设备身份。"));
        return;
    }
    // The secret was copied to the vault for the async save. Keep it only in memory for the
    // current credential lease; neither token nor private key enters QSettings or a property.
    wipe(m_devicePrivateKey);
    wipe(m_deviceToken);
    m_devicePrivateKey = std::move(m_pendingEnrollment->privateKey);
    m_deviceToken = std::move(m_pendingEnrollment->deviceToken);
    m_devices.setLocalDeviceId(m_pendingEnrollment->deviceId);
    wipe(m_pendingEnrollment->privateKey);
    wipe(m_pendingEnrollment->deviceToken);
    m_pendingEnrollment.reset();
    emit localEnrollmentChanged();
    setState(Ready);
    startHeartbeatLease();
    refreshDevices();
}

void AgentAccountController::handleSuccessfulLogin(const AgentApiResult &result) {
    QByteArray token = result.body.value(QStringLiteral("accessToken")).toString().toUtf8();
    const QString serverId = result.body.value(QStringLiteral("serverId")).toString();
    if (!validToken(token) || !validServerId(serverId)) {
        wipe(token);
        setError(QStringLiteral("账户服务器返回了无效的登录凭据。"));
        return;
    }
    wipe(m_ownerToken);
    m_ownerToken = std::move(token);
    setSetupRequired(false);
    if (m_serverId != serverId) {
        m_serverId = serverId;
        emit serverIdChanged();
    }
    persistPublicSettings();
    setState(SignedIn);
    if (localEnrolled())
        startHeartbeatLease();
    m_refreshTimer.start();
    refreshDevices();
}

void AgentAccountController::refreshDevices() {
    if (!signedIn())
        return;
    m_devices.setLoading(true);
    track(m_api->devices(m_ownerToken), Request::Refresh);
}

void AgentAccountController::startHeartbeatLease() {
    if (!validToken(m_deviceToken))
        return;
    m_heartbeatLeaseUntil = QDateTime::currentDateTimeUtc().addMSecs(HeartbeatLeaseMs);
    sendHeartbeat();
    m_heartbeatTimer.start();
}

void AgentAccountController::sendHeartbeat() {
    if (!m_persistentDeviceHost &&
        !heartbeatShouldContinue(validToken(m_deviceToken), signedIn(),
                                 QDateTime::currentDateTimeUtc(), m_heartbeatLeaseUntil)) {
        m_heartbeatTimer.stop();
        return;
    }
    if (!validToken(m_deviceToken)) {
        m_heartbeatTimer.stop();
        return;
    }
    track(m_api->heartbeat(m_deviceToken, currentCapabilities()),
          Request::Heartbeat);
}

QJsonObject AgentAccountController::currentCapabilities() const {
    auto capabilities = capabilitiesForPlatform(platformName(), platformSessionType());
    const auto sink = AgentGamepadSink::createNative();
    capabilities.insert(QStringLiteral("nativeGamepad"), sink && sink->info().available);
    return capabilities;
}

void AgentAccountController::expireAuthentication() {
    ++m_generation;
    m_pendingRequests.clear();
    clearOwnerToken();
    m_refreshTimer.stop();
    m_devices.setLoading(false);
    m_devices.setStale(true);
    if (m_errorMessage != QStringLiteral("登录状态已过期，请重新登录。")) {
        m_errorMessage = QStringLiteral("登录状态已过期，请重新登录。");
        emit errorMessageChanged();
    }
    setState(AuthExpired);
}

quint64 AgentAccountController::track(const quint64 requestId, const Request kind) {
    m_pendingRequests.insert(requestId, {kind, m_generation});
    return requestId;
}

bool AgentAccountController::current(const PendingRequest &pending) const noexcept {
    return pending.generation == m_generation;
}

bool AgentAccountController::validServerId(const QStringView id) noexcept {
    if (id.size() != 64)
        return false;
    return std::all_of(id.cbegin(), id.cend(), [](const QChar c) {
        return c.isDigit() || (c >= QLatin1Char('a') && c <= QLatin1Char('f'));
    });
}

bool AgentAccountController::validDeviceId(const QStringView id) noexcept {
    if (id.size() != 32)
        return false;
    return std::all_of(id.cbegin(), id.cend(), [](const QChar c) {
        return c.isDigit() || (c >= QLatin1Char('a') && c <= QLatin1Char('f'));
    });
}

bool AgentAccountController::validDisplayName(const QStringView name) noexcept {
    if (name.isEmpty() || name.size() > 128 || name != name.trimmed())
        return false;
    return std::none_of(name.cbegin(), name.cend(), [](const QChar c) {
        return c.isNull() || c == QLatin1Char('\r') || c == QLatin1Char('\n');
    });
}

bool AgentAccountController::validToken(const QByteArray &token) noexcept {
    return token.size() >= 32 && token.size() <= 128 && !token.contains(' ') &&
           !token.contains('\r') && !token.contains('\n');
}

QString AgentAccountController::platformName() {
    QString name = QSysInfo::productType().trimmed();
    if (name.isEmpty())
        name = QStringLiteral("unknown");
    return name.left(64);
}

QString AgentAccountController::platformSessionType() {
    return qEnvironmentVariable("XDG_SESSION_TYPE").trimmed().toLower();
}

QJsonObject AgentAccountController::capabilitiesForPlatform(QString platform, QString sessionType) {
    platform = platform.trimmed().toLower();
    sessionType = sessionType.trimmed().toLower();
    // Android needs MediaProjection, which this Agent runtime does not host. Linux Wayland is
    // advertised only by builds that include the combined RemoteDesktop/ScreenCast portal.
    const bool nonLinuxDesktop =
        platform == QStringLiteral("windows") || platform == QStringLiteral("android") ||
        platform == QStringLiteral("osx") || platform == QStringLiteral("ios");
    const bool linuxWayland = sessionType == QStringLiteral("wayland") && !nonLinuxDesktop;
#if defined(REMOTE_HAS_WAYLAND_PORTAL)
    constexpr bool hasWaylandPortal = true;
#else
    constexpr bool hasWaylandPortal = false;
#endif
    const bool screenCapture = platform != QStringLiteral("android") &&
                               (!linuxWayland || hasWaylandPortal);
#if defined(REMOTE_HAS_LIBDATACHANNEL)
    constexpr bool hasFileTransport = true;
#else
    constexpr bool hasFileTransport = false;
#endif
    // Windows' per-user Agent Host presents a native consent prompt and saves
    // accepted files atomically. Linux desktop endpoints use the in-app panel.
    // Android host capture is not implemented and Apple hosts remain unverified,
    // so those platforms must not advertise a receiver they cannot service.
    const bool fileTransfer = hasFileTransport &&
                              (platform == QStringLiteral("windows") || !nonLinuxDesktop);
#if defined(REMOTE_HAS_FFMPEG_AUDIO)
    constexpr bool hasOpusAudio = true;
#else
    constexpr bool hasOpusAudio = false;
#endif
#if defined(REMOTE_HAS_PIPEWIRE_AUDIO)
    constexpr bool hasPipeWireAudio = true;
#else
    constexpr bool hasPipeWireAudio = false;
#endif
    const bool audioPlayback = hasOpusAudio && platform != QStringLiteral("osx") &&
                               platform != QStringLiteral("ios");
    const bool audioCapture = hasOpusAudio &&
                              (platform == QStringLiteral("windows") ||
                               (!nonLinuxDesktop && hasPipeWireAudio));
    return {{QStringLiteral("screenCapture"), screenCapture},
            {QStringLiteral("clipboard"), true},
            {QStringLiteral("audioPlayback"), audioPlayback},
            {QStringLiteral("audioCapture"), audioCapture},
            {QStringLiteral("fileTransfer"), fileTransfer},
            {QStringLiteral("nativeGamepad"), false}};
}

bool AgentAccountController::heartbeatShouldContinue(const bool hasValidDeviceCredential,
                                                     const bool isSignedIn, const QDateTime now,
                                                     const QDateTime leaseUntil) noexcept {
    return hasValidDeviceCredential && (isSignedIn || now <= leaseUntil);
}

} // namespace remote::agent
