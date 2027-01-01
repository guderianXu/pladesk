#include "core/SessionController.h"

#include "core/ClipboardMimeCodec.h"
#include "core/ConnectionRequest.h"
#include "core/RemoteDisplaySizing.h"

#ifdef REMOTE_PLANUX_KEYCHAIN
#include "security/PasswordManager.h"
#include <QFutureWatcher>
#include <QProcess>
#include <QtConcurrentRun>
#endif
#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QDebug>
#include <QMimeData>
#include <Qt>

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

namespace remote {
namespace {

void clearSecret(QString &secret)
{
    if (!secret.isEmpty())
        secret.fill(QChar(u'\0'));
    secret.clear();
    secret.squeeze();
}

QClipboard *applicationClipboard()
{
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        return nullptr;
    return QGuiApplication::clipboard();
}

} // namespace

bool SessionController::nativeKeychain() const
{
#ifdef REMOTE_PLANUX_KEYCHAIN
    return true;
#else
    return false;
#endif
}

void SessionController::openKeychain()
{
#ifdef REMOTE_PLANUX_KEYCHAIN
    if (!m_storeAvailable && !QProcess::startDetached(QStringLiteral("/usr/bin/planux-keychain"),
                                                    {QStringLiteral("open")}))
        setStorageMessage(QStringLiteral("无法启动 Planux 钥匙串，请检查系统安装。"));
#endif
}

SessionController::SessionController(QObject *parent)
    : QObject(parent)
    , m_certificateTrust(&m_settings)
    , m_profiles(&m_settings)
{
#ifdef REMOTE_PLANUX_KEYCHAIN
    // A lock, expiry or unlock may happen while the form remains open. Probes
    // never renew the service deadline or block the GUI thread.
    auto *probe = new QFutureWatcher<bool>(this);
    auto *timer = new QTimer(this);
    connect(probe, &QFutureWatcher<bool>::finished, this, [this, probe] {
        const bool available = probe->result();
        if (m_storeAvailable == available) return;
        m_storeAvailable = available;
        emit credentialStoreAvailableChanged();
    });
    auto refresh = [probe] {
        if (!probe->isRunning()) probe->setFuture(QtConcurrent::run(passwords::isAvailable));
    };
    connect(timer, &QTimer::timeout, this, refresh);
    timer->start(1500);
    refresh();
#else
    m_storeAvailable = m_credentials.isAvailable();
#endif
    m_compatibilityScaling = qEnvironmentVariableIntValue(
        "REMOTE_SERVER_DPI_SCALING") != 1;

    connect(&m_profiles, &ConnectionProfileModel::countChanged,
            this, &SessionController::profileCountChanged);

    m_framePacerTimer.setSingleShot(true);
    m_framePacerTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_framePacerTimer, &QTimer::timeout, this, [this] {
        const quint64 attemptId = m_frameTimerAttemptId;
        const FramePacer::Ticket ticket = m_frameTimerTicket;
        handleFramePacerDecision(
            attemptId, m_framePacer.wake(attemptId, ticket, FramePacer::Clock::now()));
    });

    m_resizeTimeout.setSingleShot(true);
    m_resizeTimeout.setInterval(5000);
    connect(&m_resizeTimeout, &QTimer::timeout, this, [this] {
        if (!active() || !m_resizePending)
            return;
        QString message;
        if (m_resizeAppliedAwaitingFrame) {
            message = QStringLiteral("远端已切换显示设置，但尚未返回新画面");
        } else {
            const QString current = m_remoteWidth > 0 && m_remoteHeight > 0
                ? QStringLiteral("，当前仍为 %1 × %2 / %3%")
                      .arg(m_remoteWidth).arg(m_remoteHeight).arg(m_remoteScaleFactor)
                : QString();
            message = QStringLiteral("服务器未应用所选显示设置%1").arg(current);
        }
        m_resizeAppliedAwaitingFrame = false;
        m_scaleChangePending = false;
        setResizeState(false, message);
    });

    connect(&m_backend, &FreeRdpBackend::connected, this, [this](quint64 attemptId) {
        if (attemptId != m_currentAttemptId)
            return;
        m_reconnectAttempt = 0;
        m_reconnectMaximumAttempts = 0;
        m_reconnectInProgress = false;
        setErrorMessage({});
        setState(State::Connected);
        finishSuccessfulConnection();
    });
    connect(&m_backend, &FreeRdpBackend::reconnecting, this,
            [this](quint64 attemptId, quint32 currentAttempt, quint32 maximumAttempts) {
                if (attemptId != m_currentAttemptId)
                    return;
                stopFramePacing();
                m_resizeTimeout.stop();
                m_resizeAppliedAwaitingFrame = false;
                m_scaleChangePending = false;
                setResizeState(false, {});
                m_reconnectAttempt = currentAttempt;
                m_reconnectMaximumAttempts = maximumAttempts;
                m_reconnectInProgress = true;
                setNetworkMessage(QStringLiteral("网络中断，正在重连（%1/%2）")
                                      .arg(currentAttempt).arg(maximumAttempts));
                emit frameReady({});
                if (m_state == State::Reconnecting)
                    emit stateChanged();
                else
                    setState(State::Reconnecting);
            });
    connect(&m_backend, &FreeRdpBackend::reconnected, this, [this](quint64 attemptId) {
        if (attemptId != m_currentAttemptId || !m_reconnectInProgress)
            return;
        m_reconnectAttempt = 0;
        m_reconnectMaximumAttempts = 0;
        m_reconnectInProgress = false;
        resetNetworkQuality();
        setErrorMessage({});
        m_framePacer.start(attemptId);
        setState(State::Connected);
        if (QClipboard *clipboard = applicationClipboard()) {
            ClipboardPayload payload = ClipboardMimeCodec::fromMimeData(
                clipboard->mimeData(QClipboard::Clipboard));
            m_lastClipboard.clear();
            m_lastClipboard = payload;
            m_backend.setLocalClipboard(std::move(payload), attemptId);
        }
        // A codec/channel thread can publish the first restored frame just
        // before this queued signal reaches the GUI. Consume the mailbox once
        // so an earlier ignored frameAvailable notification cannot leave its
        // pending flag armed until some unrelated later update.
        deliverLatestFrame(attemptId);
    });
    connect(&m_backend, &FreeRdpBackend::disconnected, this, [this](quint64 attemptId) {
        if (attemptId == m_disconnectingAttemptId) {
            stopFramePacing();
            resetRemoteResolutionState();
            m_reconnectAttempt = 0;
            m_reconnectMaximumAttempts = 0;
            m_reconnectInProgress = false;
            resetNetworkQuality();
            m_disconnectingAttemptId = 0;
            m_lastClipboard.clear();
            clearPendingConnection();
            setActiveHost({});
            setState(State::Idle);
            return;
        }
        if (attemptId != m_currentAttemptId)
            return;
        stopFramePacing();
        resetRemoteResolutionState();
        m_reconnectAttempt = 0;
        m_reconnectMaximumAttempts = 0;
        m_reconnectInProgress = false;
        resetNetworkQuality();
        m_lastClipboard.clear();
        clearPendingConnection();
        setActiveHost({});
        if (m_state != State::Failed)
            setState(State::Idle);
    });
    connect(&m_backend, &FreeRdpBackend::failed, this,
            [this](quint64 attemptId, const QString &message) {
                if (attemptId == m_disconnectingAttemptId)
                    return;
                if (attemptId != m_currentAttemptId)
                    return;
                stopFramePacing();
                resetRemoteResolutionState();
                m_reconnectAttempt = 0;
                m_reconnectMaximumAttempts = 0;
                m_reconnectInProgress = false;
                resetNetworkQuality();
                m_lastClipboard.clear();
                clearPendingConnection();
                setActiveHost({});
                setErrorMessage(message);
                setState(State::Failed);
            });
    connect(&m_backend, &FreeRdpBackend::networkMetrics, this,
            [this](quint64 attemptId, quint32 rtt, quint32 bandwidth) {
                if (attemptId != m_currentAttemptId
                    || (m_state != State::Connecting && m_state != State::Connected))
                    return;
                if (!m_networkQuality.addSample({rtt, bandwidth}))
                    return;
                switch (m_networkQuality.level()) {
                case NetworkQualityMonitor::Level::Stable:
                    setNetworkMessage({});
                    break;
                case NetworkQualityMonitor::Level::Degraded:
                    setNetworkMessage(QStringLiteral("网络波动，画面可能暂时变慢"));
                    break;
                case NetworkQualityMonitor::Level::QualityReduced:
                    setNetworkMessage(QStringLiteral("网络较差，正在自适应画质"));
                    break;
                }
            });
    connect(&m_backend, &FreeRdpBackend::remoteClipboard, this,
            [this](quint64 attemptId, const ClipboardPayload &payload) {
                if (attemptId != m_currentAttemptId || !active() || payload.isEmpty())
                    return;
                QClipboard *clipboard = applicationClipboard();
                if (!clipboard)
                    return;
                const ClipboardPayload current = ClipboardMimeCodec::fromMimeData(
                    clipboard->mimeData(QClipboard::Clipboard));
                if (current == payload)
                    return;
                auto mimeData = ClipboardMimeCodec::toMimeData(payload);
                if (!mimeData || mimeData->formats().isEmpty())
                    return;
                m_lastClipboard.clear();
                m_lastClipboard = payload;
                clipboard->setMimeData(mimeData.release(), QClipboard::Clipboard);
            });
    connect(&m_backend, &FreeRdpBackend::remoteCursorImage, this,
            [this](quint64 attemptId, const QImage &image, int hotX, int hotY) {
                if (attemptId == m_currentAttemptId && active())
                    emit remoteCursorImage(image, hotX, hotY);
            });
    connect(&m_backend, &FreeRdpBackend::remoteCursorHidden, this,
            [this](quint64 attemptId) {
                if (attemptId == m_currentAttemptId && active())
                    emit remoteCursorHidden();
            });
    connect(&m_backend, &FreeRdpBackend::remoteCursorDefault, this,
            [this](quint64 attemptId) {
                if (attemptId == m_currentAttemptId && active())
                    emit remoteCursorDefault();
            });

    if (QClipboard *clipboard = applicationClipboard()) {
        connect(clipboard, &QClipboard::dataChanged, this, [this] {
            if (!active())
                return;
            synchronizeLocalClipboard();
        });
    }
    connect(&m_backend, &FreeRdpBackend::frameAvailable, this,
            [this](quint64 attemptId) {
                handleFramePacerDecision(
                    attemptId,
                    m_framePacer.frameAvailable(attemptId, FramePacer::Clock::now()));
            });
    connect(&m_backend, &FreeRdpBackend::framebufferReset, this,
            [this](quint64 attemptId, quint32 width, quint32 height) {
                if (attemptId != m_currentAttemptId)
                    return;

                // A server-applied desktop resize invalidates both the old
                // texture and its mouse coordinate system. Drop it before the
                // first frame of the new framebuffer arrives.
                m_framePacerTimer.stop();
                m_frameTimerAttemptId = 0;
                m_frameTimerTicket = 0;
                m_framePacer.start(attemptId);
                setRemoteResolution(static_cast<int>(width), static_cast<int>(height));
                if (static_cast<int>(width) == m_requestedRemoteWidth
                    && static_cast<int>(height) == m_requestedRemoteHeight) {
                    // A resize may be applied just after the five-second
                    // response timeout. Treat the protocol callback as the
                    // authoritative acknowledgement and wait for its first
                    // drawable frame instead of leaving a stale warning.
                    m_resizeAppliedAwaitingFrame = true;
                    setResizeState(true, {});
                    m_resizeTimeout.start();
                }
                emit frameReady({});
            });
    connect(&m_backend, &FreeRdpBackend::resizeFailed, this,
            [this](quint64 attemptId, const QString &message) {
                if (attemptId != m_currentAttemptId)
                    return;
                m_resizeTimeout.stop();
                m_resizeAppliedAwaitingFrame = false;
                m_scaleChangePending = false;
                setResizeState(false, message);
            });
    connect(&m_backend, &FreeRdpBackend::certificateRequested, this,
            [this](quint64 attemptId, const QString &host, quint16 port,
                   const QString &fingerprint, bool backendReportedChange) {
                if (attemptId != m_currentAttemptId)
                    return;
                const CertificateTrustStore::Match match =
                    m_certificateTrust.match(host, port, fingerprint);
                if (match == CertificateTrustStore::Match::Trusted) {
                    m_backend.answerCertificate(true);
                    return;
                }
                m_pendingCertificateAttemptId = attemptId;
                m_pendingCertificateHost = host;
                m_pendingCertificatePort = port;
                m_pendingCertificateFingerprint = fingerprint;
                setState(State::CertificateReview);
                emit certificateChallenge(
                    host, port, fingerprint,
                    backendReportedChange || match == CertificateTrustStore::Match::Changed);
            });

    connect(&m_credentials, &CredentialStore::readFinished, this,
            [this](const QString &profileId, quint64 operationId, CredentialResult result) {
                if (operationId != m_pendingReadOperationId
                    || profileId != m_pendingReadProfileId
                    || m_currentAttemptId == 0) {
                    clearSecret(result.secret);
                    return;
                }

                m_pendingReadOperationId = 0;
                m_pendingReadProfileId.clear();
                refreshCredentialBusy();

                if (!result.ok()) {
                    if (result.status == CredentialStatus::NotFound) {
                        m_profiles.setHasStoredPassword(profileId, false);
                        emit profileCredentialStateChanged(profileId, false);
                    }
                    clearSecret(result.secret);
                    clearPendingConnection();
                    setActiveHost({});
                    setErrorMessage(credentialFailureMessage(result, QStringLiteral("读取")));
                    setState(State::Failed);
                    return;
                }

                ConnectionRequest request;
                request.host = m_pendingProfile.host;
                request.port = static_cast<quint16>(m_pendingProfile.port);
                request.username = m_pendingProfile.username;
                request.password = std::move(result.secret);
                request.domain = m_pendingProfile.domain;
                request.width = m_pendingWidth;
                request.height = m_pendingHeight;
                request.desktopScaleFactor = m_pendingDesktopScaleFactor;
                startBackend(std::move(request), false);
            });

    connect(&m_credentials, &CredentialStore::writeFinished, this,
            [this](const QString &profileId, quint64 operationId, CredentialResult result) {
                const auto operation = m_pendingCredentialWrites.constFind(operationId);
                if (operation == m_pendingCredentialWrites.cend()
                    || operation->profileId != profileId)
                    return;
                m_pendingCredentialWrites.remove(operationId);

                const bool removalWaiting = m_profilesAwaitingCredentialRemoval.contains(profileId);
                if (!removalWaiting && m_profiles.profile(profileId).has_value()) {
                    if (result.ok()) {
                        m_profiles.setHasStoredPassword(profileId, true);
                        emit profileCredentialStateChanged(profileId, true);
                        setStorageMessage(QStringLiteral("连接与密码已保存到系统凭据库"));
                    } else {
                        // A failed overwrite does not remove the old entry. Keep its
                        // deletion handle until the service confirms absence.
                        setStorageMessage(QStringLiteral("连接信息已保存，但%1")
                                              .arg(credentialFailureMessage(
                                                  result, QStringLiteral("保存密码"))));
                        emit passwordSaveFailed();
                    }
                }

                if (removalWaiting && !hasPendingCredentialWrite(profileId)) {
                    m_profilesAwaitingCredentialRemoval.remove(profileId);
                    startCredentialRemoval(profileId);
                }
                refreshCredentialBusy();
            });

    connect(&m_credentials, &CredentialStore::removeFinished, this,
            [this](const QString &profileId, quint64 operationId, CredentialResult result) {
                const auto operation = m_pendingCredentialRemovals.constFind(operationId);
                if (operation == m_pendingCredentialRemovals.cend()
                    || operation.value() != profileId) {
                    return;
                }
                m_pendingCredentialRemovals.remove(operationId);
                m_profilesAwaitingCredentialRemoval.remove(profileId);
                if (result.ok() || result.status == CredentialStatus::NotFound) {
                    if (m_profiles.removeProfile(profileId)) emit profileRemoved(profileId);
                    setStorageMessage(QStringLiteral("已删除连接及其系统凭据"));
                } else {
                    setStorageMessage(QStringLiteral("连接已保留，请解锁凭据库后重试。%1")
                                          .arg(credentialFailureMessage(
                                              result, QStringLiteral("删除系统凭据"))));
                }
                refreshCredentialBusy();
            });
}

QString SessionController::stateLabel() const
{
    switch (m_state) {
    case State::Idle: return QStringLiteral("未连接");
    case State::Connecting: return QStringLiteral("正在连接");
    case State::CertificateReview: return QStringLiteral("等待证书确认");
    case State::Connected: return QStringLiteral("已连接");
    case State::Reconnecting:
        return QStringLiteral("正在重连（%1/%2）")
            .arg(m_reconnectAttempt)
            .arg(m_reconnectMaximumAttempts);
    case State::Disconnecting: return QStringLiteral("正在断开");
    case State::Failed: return QStringLiteral("连接失败");
    }
    return {};
}

void SessionController::connectToHost(const QString &host, int port, const QString &username,
                                      const QString &password, const QString &domain,
                                      bool rememberConnection, const QString &profileId,
                                      int width, int height, int desktopScaleFactor)
{
    if (m_state == State::Connecting || m_state == State::CertificateReview
        || m_state == State::Connected || m_state == State::Reconnecting
        || m_state == State::Disconnecting
        || m_credentialBusy) {
        setErrorMessage(QStringLiteral("请先取消或断开当前连接"));
        return;
    }

    ConnectionRequest request;
    request.host = host.trimmed();
    request.port = (port > 0 && port <= 65535) ? static_cast<quint16>(port) : 0;
    request.username = username.trimmed();
    request.password = password;
    request.domain = domain.trimmed();
    request.width = (width > 0) ? static_cast<quint32>(width & ~1) : 0;
    request.height = (height > 0) ? static_cast<quint32>(height) : 0;
    request.desktopScaleFactor = desktopScaleFactor > 0
        ? static_cast<quint32>(desktopScaleFactor) : 0;
    request.normalizeEndpoint();
    if (request.host != host.trimmed() || request.port != port)
        emit endpointNormalized(request.host, request.port);

    const QString validationError = request.validationError();
    if (!validationError.isEmpty()) {
        setErrorMessage(validationError);
        setState(State::Failed);
        return;
    }
    if (request.password.toUtf8().size() > kMaximumPasswordBytes) {
        setErrorMessage(QStringLiteral("密码过长，UTF-8 编码后不能超过 %1 字节")
                            .arg(kMaximumPasswordBytes));
        setState(State::Failed);
        return;
    }

    ++m_currentAttemptId;
    clearPendingConnection();
    resetRemoteResolutionState();
    m_reconnectAttempt = 0;
    m_reconnectMaximumAttempts = 0;
    m_reconnectInProgress = false;
    m_lastClipboard.clear();
    setStorageMessage({});
    setErrorMessage({});
    setActiveHost(request.host);

    m_pendingProfile.host = request.host;
    m_pendingProfile.port = request.port;
    m_pendingProfile.username = request.username;
    m_pendingProfile.domain = request.domain;
    m_pendingWidth = request.width;
    m_pendingHeight = request.height;
    m_pendingDesktopScaleFactor = request.desktopScaleFactor;
    m_shouldSaveProfile = rememberConnection;

    const auto selectedProfile = m_profiles.profile(profileId);
    const bool selectedIdentityMatches = selectedProfile.has_value()
        && selectedProfile->matches(request.host, request.port, request.username, request.domain);
    if (selectedIdentityMatches) {
        m_existingProfileId = selectedProfile->id;
        m_pendingProfile.id = selectedProfile->id;
    } else if (!profileId.isEmpty() && request.password.isEmpty()) {
        clearPendingConnection();
        setActiveHost({});
        setErrorMessage(selectedProfile.has_value()
                            ? QStringLiteral("已保存连接的信息已被修改，请重新输入密码")
                            : QStringLiteral("该已保存连接已不存在，请重新选择或输入密码"));
        setState(State::Failed);
        return;
    }

    const bool inputPasswordProvided = !request.password.isEmpty();
    if (inputPasswordProvided && rememberConnection && credentialStoreAvailable())
        m_passwordToSave = request.password;

    if (!inputPasswordProvided && selectedIdentityMatches
        && selectedProfile->hasStoredPassword) {
        m_pendingReadProfileId = selectedProfile->id;
        m_pendingReadOperationId = ++m_nextCredentialOperationId;
        refreshCredentialBusy();
        setState(State::Connecting);
        m_credentials.read(m_pendingReadProfileId, selectedProfile->credentialBinding(),
                           m_pendingReadOperationId);
        return;
    }

    startBackend(std::move(request), inputPasswordProvided);
}

void SessionController::startBackend(ConnectionRequest request, bool inputPasswordProvided)
{
    if (request.password.toUtf8().size() > kMaximumPasswordBytes) {
        clearSecret(request.password);
        clearPendingConnection();
        setActiveHost({});
        setErrorMessage(QStringLiteral("系统凭据库中的密码过长，请输入新密码"));
        setState(State::Failed);
        return;
    }

    if (inputPasswordProvided)
        emit passwordInputConsumed();
    const EffectiveRemoteDisplayLayout display = remoteDisplayLayout(
        request.width, request.height, request.desktopScaleFactor,
        m_compatibilityScaling ? RemoteScalingMode::Compatibility
                               : RemoteScalingMode::ServerDpi);
    request.width = display.width;
    request.height = display.height;
    request.desktopScaleFactor = display.protocolDesktopScaleFactor;
    m_requestedRemoteWidth = static_cast<int>(display.width);
    m_requestedRemoteHeight = static_cast<int>(display.height);
    m_requestedRemoteScaleFactor = static_cast<int>(display.contentScaleFactor);
    m_remoteScaleFactor = m_requestedRemoteScaleFactor;
    emit resizeStateChanged();
    setErrorMessage({});
    setState(State::Connecting);
    m_framePacerTimer.stop();
    m_frameTimerAttemptId = 0;
    m_frameTimerTicket = 0;
    m_framePacer.start(m_currentAttemptId);
    resetNetworkQuality();
    ClipboardPayload initialClipboard;
    if (QClipboard *clipboard = applicationClipboard()) {
        initialClipboard = ClipboardMimeCodec::fromMimeData(
            clipboard->mimeData(QClipboard::Clipboard));
        m_lastClipboard.clear();
        m_lastClipboard = initialClipboard;
        if (initialClipboard.hasFile)
            qInfo("RDP file clipboard: local single-file selection recognized at connect");
    }
    m_backend.connectTo(std::move(request), m_currentAttemptId,
                        std::move(initialClipboard));
}

void SessionController::finishSuccessfulConnection()
{
    QString savedProfileId;
    if (m_shouldSaveProfile) {
        m_pendingProfile.lastUsed = QDateTime::currentDateTimeUtc();
        savedProfileId = m_profiles.upsert(m_pendingProfile);
        const auto savedProfile = m_profiles.profile(savedProfileId);
        emit profileSaved(savedProfileId,
                          savedProfile.has_value() && savedProfile->hasStoredPassword);
    } else if (!m_existingProfileId.isEmpty()) {
        m_profiles.touch(m_existingProfileId);
    }

    if (!savedProfileId.isEmpty() && !m_passwordToSave.isEmpty()) {
        const quint64 operationId = ++m_nextCredentialOperationId;
        m_pendingCredentialWrites.insert(operationId, {savedProfileId});
        refreshCredentialBusy();
        const auto savedProfile = m_profiles.profile(savedProfileId);
        if (savedProfile.has_value()) {
            m_credentials.write(savedProfileId, savedProfile->credentialBinding(),
                                m_passwordToSave, operationId);
        } else {
            m_pendingCredentialWrites.remove(operationId);
            refreshCredentialBusy();
        }
    } else if (!savedProfileId.isEmpty()) {
        setStorageMessage(credentialStoreAvailable()
                              ? QStringLiteral("连接信息已保存；没有新的密码需要写入")
                              : QStringLiteral("凭据库不可用，仅保存了连接信息，未保存新密码"));
    }

    clearPendingConnection();
}

void SessionController::disconnectFromHost()
{
    if (m_state == State::Disconnecting)
        return;
    if (m_state == State::Idle && !m_credentialBusy)
        return;

    const bool backendWasRunning = m_backend.running();
    m_disconnectingAttemptId = backendWasRunning ? m_currentAttemptId : 0;
    ++m_currentAttemptId;
    m_pendingReadOperationId = 0;
    m_pendingReadProfileId.clear();
    refreshCredentialBusy();
    clearPendingConnection();
    stopFramePacing();
    resetRemoteResolutionState();
    m_reconnectInProgress = false;
    resetNetworkQuality();
    m_lastClipboard.clear();
    setState(State::Disconnecting);
    m_backend.disconnectFromHost();
    if (!backendWasRunning) {
        setActiveHost({});
        setState(State::Idle);
    }
}

void SessionController::respondToCertificate(bool accept)
{
    if (m_state != State::CertificateReview
        || m_pendingCertificateAttemptId != m_currentAttemptId) {
        return;
    }
    const bool reconnectCertificate = m_reconnectInProgress;
    if (accept) {
        if (!m_certificateTrust.trust(m_pendingCertificateHost,
                                      m_pendingCertificatePort,
                                      m_pendingCertificateFingerprint)) {
            setStorageMessage(QStringLiteral(
                "本次已接受证书，但无法保存信任记录；下次连接仍需确认"));
        }
        setState(State::Connecting);
    }
    clearPendingCertificate();
    m_backend.answerCertificate(accept);
    if (!accept && reconnectCertificate)
        disconnectFromHost();
}

void SessionController::setKeyboardCaptured(bool captured)
{
    if (m_keyboardCaptured == captured)
        return;
    if (!captured && active()) {
        // Never leave a modifier logically held on the remote side when capture is released.
        constexpr int modifiers[] = {Qt::Key_Meta, Qt::Key_Super_R, Qt::Key_Shift,
                                     Qt::Key_Alt, Qt::Key_Control};
        for (const int key : modifiers)
            m_backend.sendKey(key, false, false, {}, m_currentAttemptId);
    }
    if (!captured)
        m_localControlHeld = false;
    m_keyboardCaptured = captured;
    emit keyboardCapturedChanged();
    if (captured)
        restoreInputFocus();
}

void SessionController::requestRemoteResize(int width, int height)
{
    requestRemoteDisplay(width, height, m_remoteScaleFactor);
}

void SessionController::requestRemoteDisplay(int width, int height,
                                             int desktopScaleFactor)
{
    if (!active() || width < 640 || height < 480 || width > 8192 || height > 8192)
        return;
    if (desktopScaleFactor < 100 || desktopScaleFactor > 500)
        return;

    const EffectiveRemoteDisplayLayout display = remoteDisplayLayout(
        static_cast<quint32>(width), static_cast<quint32>(height),
        static_cast<quint32>(desktopScaleFactor),
        m_compatibilityScaling ? RemoteScalingMode::Compatibility
                               : RemoteScalingMode::ServerDpi);
    const int requestedWidth = static_cast<int>(display.width);
    const int requestedHeight = static_cast<int>(display.height);
    const int requestedScale = static_cast<int>(display.contentScaleFactor);

    if (!m_resizePending && requestedWidth == m_remoteWidth
        && requestedHeight == m_remoteHeight
        && requestedScale == m_remoteScaleFactor) {
        setResizeState(false, {});
        return;
    }

    // Two base-resolution/scale combinations can resolve to the same
    // compatibility framebuffer. In that case the visible result is already
    // applied, so only update the descriptive scale value.
    if (m_compatibilityScaling && !m_resizePending
        && requestedWidth == m_remoteWidth && requestedHeight == m_remoteHeight) {
        m_requestedRemoteWidth = requestedWidth;
        m_requestedRemoteHeight = requestedHeight;
        m_requestedRemoteScaleFactor = requestedScale;
        m_remoteScaleFactor = requestedScale;
        setResizeState(false, {});
        emit resizeStateChanged();
        return;
    }

    m_requestedRemoteWidth = requestedWidth;
    m_requestedRemoteHeight = requestedHeight;
    m_requestedRemoteScaleFactor = requestedScale;
    m_scaleChangePending = !m_compatibilityScaling
        && requestedScale != m_remoteScaleFactor;
    m_resizeAppliedAwaitingFrame = false;
    setResizeState(true, {});
    m_resizeTimeout.start();
    m_backend.requestResize(display.width, display.height,
                            display.protocolDesktopScaleFactor, m_currentAttemptId);
}

void SessionController::sendWinD()
{
    if (!active())
        return;
    constexpr int keys[] = {Qt::Key_Meta, Qt::Key_D};
    for (const int key : keys)
        m_backend.sendKey(key, true, false, {}, m_currentAttemptId);
    for (auto it = std::rbegin(keys); it != std::rend(keys); ++it)
        m_backend.sendKey(*it, false, false, {}, m_currentAttemptId);
}

void SessionController::sendCtrlAltDelete()
{
    if (!active())
        return;
    constexpr int keys[] = {Qt::Key_Control, Qt::Key_Alt, Qt::Key_Delete};
    for (const int key : keys)
        m_backend.sendKey(key, true, false, {}, m_currentAttemptId);
    for (auto it = std::rbegin(keys); it != std::rend(keys); ++it)
        m_backend.sendKey(*it, false, false, {}, m_currentAttemptId);
}

void SessionController::sendText(const QString &text)
{
    if (!active() || text.isEmpty())
        return;

    // IMEs can commit more than one code unit at a time. FreeRDP's Unicode
    // keyboard path consumes UTF-16 code units and emits paired down/up events.
    // Bound one commit so a faulty input method cannot flood the input queue.
    m_backend.sendKey(Qt::Key_unknown, true, false, text.left(1024), m_currentAttemptId);
}

void SessionController::sendRemoteKey(int qtKey)
{
    if (!active() || qtKey == Qt::Key_unknown)
        return;
    m_backend.sendKey(qtKey, true, false, {}, m_currentAttemptId);
    m_backend.sendKey(qtKey, false, false, {}, m_currentAttemptId);
}

void SessionController::selectProfile(const QString &profileId)
{
    if (m_credentialBusy || sessionVisible())
        return;
    const auto profile = m_profiles.profile(profileId);
    if (!profile.has_value())
        return;
    emit profileSelected(profile->id, profile->host, profile->port, profile->username,
                         profile->domain, profile->hasStoredPassword);
}

void SessionController::removeProfile(const QString &profileId)
{
    const auto profile = m_profiles.profile(profileId);
    if (!profile.has_value())
        return;

    const bool disconnectProfileAttempt = m_pendingProfile.id == profileId
        && (m_state == State::Connecting || m_state == State::CertificateReview);

    if (m_credentialBusy && m_pendingReadProfileId == profileId) {
        ++m_currentAttemptId;
        m_pendingReadOperationId = 0;
        m_pendingReadProfileId.clear();
        refreshCredentialBusy();
        clearPendingConnection();
        setActiveHost({});
        setState(State::Idle);
    }

    // Removing the profile invalidates a credential read even after that read has
    // completed and FreeRDP has started. Disconnect before deleting its credential.
    if (disconnectProfileAttempt)
        disconnectFromHost();

    if (m_existingProfileId == profileId) {
        m_existingProfileId.clear();
        m_pendingProfile.id.clear();
        m_shouldSaveProfile = false;
        clearSecret(m_passwordToSave);
    }

    if (m_profilesAwaitingCredentialRemoval.contains(profileId)) return;
    if (hasPendingCredentialWrite(profileId)) {
        m_profilesAwaitingCredentialRemoval.insert(profileId);
    } else if (!profile->hasStoredPassword && !credentialStoreAvailable()) {
        if (m_profiles.removeProfile(profileId)) emit profileRemoved(profileId);
    } else {
        startCredentialRemoval(profileId);
    }
}

void SessionController::sendKey(int qtKey, bool pressed, bool autoRepeat, const QString &text)
{
    if (!active() || !m_keyboardCaptured)
        return;
    if (qtKey == Qt::Key_Control)
        m_localControlHeld = pressed;
    if (pressed && qtKey == Qt::Key_V && m_localControlHeld)
        synchronizeLocalClipboard();
    m_backend.sendKey(qtKey, pressed, autoRepeat, text, m_currentAttemptId);
}

void SessionController::synchronizeLocalClipboard()
{
    QClipboard *clipboard = applicationClipboard();
    if (!clipboard)
        return;
    ClipboardPayload payload = ClipboardMimeCodec::fromMimeData(
        clipboard->mimeData(QClipboard::Clipboard));
    if (payload == m_lastClipboard)
        return;
    if (payload.hasFile)
        qInfo("RDP file clipboard: local single-file selection recognized after copy");
    m_lastClipboard.clear();
    m_lastClipboard = payload;
    m_backend.setLocalClipboard(std::move(payload), m_currentAttemptId);
}

void SessionController::sendPointer(quint16 flags, quint16 x, quint16 y)
{
    if (active())
        m_backend.sendPointer(flags, x, y, m_currentAttemptId);
}

void SessionController::restoreInputFocus()
{
    if (active())
        m_backend.notifyLocalFocusIn(m_currentAttemptId);
}

void SessionController::clearPendingConnection()
{
    clearSecret(m_passwordToSave);
    m_pendingProfile = {};
    m_pendingWidth = 1600;
    m_pendingHeight = 900;
    m_pendingDesktopScaleFactor = 100;
    m_existingProfileId.clear();
    m_shouldSaveProfile = false;
    clearPendingCertificate();
}

void SessionController::clearPendingCertificate()
{
    m_pendingCertificateAttemptId = 0;
    m_pendingCertificateHost.clear();
    m_pendingCertificatePort = 0;
    m_pendingCertificateFingerprint.clear();
}

void SessionController::startCredentialRemoval(const QString &profileId)
{
    m_profilesAwaitingCredentialRemoval.insert(profileId);
    const quint64 operationId = ++m_nextCredentialOperationId;
    m_pendingCredentialRemovals.insert(operationId, profileId);
    refreshCredentialBusy();
    m_credentials.remove(profileId, operationId);
}

bool SessionController::hasPendingCredentialWrite(const QString &profileId) const
{
    return std::any_of(m_pendingCredentialWrites.cbegin(), m_pendingCredentialWrites.cend(),
                       [&profileId](const PendingCredentialWrite &write) {
                           return write.profileId == profileId;
                       });
}

QString SessionController::credentialFailureMessage(const CredentialResult &result,
                                                    const QString &operation) const
{
    switch (result.status) {
    case CredentialStatus::Ok:
        return {};
    case CredentialStatus::NotFound:
        return QStringLiteral("未找到已保存密码，请重新输入密码");
    case CredentialStatus::AccessDenied:
        return QStringLiteral("系统凭据库拒绝了%1操作，请解锁或授权后重试").arg(operation);
    case CredentialStatus::Unavailable:
        return QStringLiteral("没有可用的安全系统凭据库，密码不会以明文降级保存");
    case CredentialStatus::IdentityMismatch:
        return QStringLiteral("连接信息与已保存密码不匹配，请重新输入密码并保存");
    case CredentialStatus::BackendError:
        if (!result.detail.trimmed().isEmpty())
            return QStringLiteral("%1失败：%2").arg(operation, result.detail.trimmed());
        return QStringLiteral("%1失败").arg(operation);
    }
    return QStringLiteral("%1失败").arg(operation);
}

void SessionController::setState(State state)
{
    if (m_state == state)
        return;
    if (state != State::Connected)
        m_localControlHeld = false;
    m_state = state;
    emit stateChanged();
}

void SessionController::setErrorMessage(const QString &message)
{
    if (m_errorMessage == message)
        return;
    m_errorMessage = message;
    emit errorMessageChanged();
}

void SessionController::setStorageMessage(const QString &message)
{
    if (m_storageMessage == message)
        return;
    m_storageMessage = message;
    emit storageMessageChanged();
}

void SessionController::setActiveHost(const QString &host)
{
    if (m_activeHost == host)
        return;
    m_activeHost = host;
    emit activeHostChanged();
}

void SessionController::setCredentialBusy(bool busy)
{
    if (m_credentialBusy == busy)
        return;
    m_credentialBusy = busy;
    emit credentialBusyChanged();
}

void SessionController::refreshCredentialBusy()
{
    setCredentialBusy(m_pendingReadOperationId != 0 || !m_pendingCredentialWrites.isEmpty()
                      || !m_pendingCredentialRemovals.isEmpty()
                      || !m_profilesAwaitingCredentialRemoval.isEmpty());
}

void SessionController::handleFramePacerDecision(
    const quint64 attemptId, const FramePacer::Decision &decision)
{
    switch (decision.action) {
    case FramePacer::Action::Ignore:
        return;
    case FramePacer::Action::Present:
        m_framePacerTimer.stop();
        m_frameTimerAttemptId = 0;
        m_frameTimerTicket = 0;
        deliverLatestFrame(attemptId);
        return;
    case FramePacer::Action::Schedule: {
        const auto delay = std::chrono::ceil<std::chrono::milliseconds>(decision.delay);
        const auto boundedDelay = std::clamp<qint64>(
            delay.count(), 0, std::numeric_limits<int>::max());
        m_frameTimerAttemptId = attemptId;
        m_frameTimerTicket = decision.ticket;
        m_framePacerTimer.start(static_cast<int>(boundedDelay));
        return;
    }
    }
}

void SessionController::deliverLatestFrame(const quint64 attemptId)
{
    QImage frame = m_backend.takeLatestFrame(attemptId);
    if (attemptId != m_currentAttemptId || frame.isNull())
        return;

    setRemoteResolution(frame.width(), frame.height());
    if (m_resizePending
        && frame.width() == m_requestedRemoteWidth
        && frame.height() == m_requestedRemoteHeight
        && (!m_scaleChangePending || m_resizeAppliedAwaitingFrame)) {
        m_resizeTimeout.stop();
        m_resizeAppliedAwaitingFrame = false;
        m_scaleChangePending = false;
        m_remoteScaleFactor = m_requestedRemoteScaleFactor;
        setResizeState(false, {});
    }
    emit frameReady(frame);
}

void SessionController::stopFramePacing()
{
    m_framePacerTimer.stop();
    m_frameTimerAttemptId = 0;
    m_frameTimerTicket = 0;
    m_framePacer.stop();
}

void SessionController::resetRemoteResolutionState()
{
    m_resizeTimeout.stop();
    const bool changed = m_remoteWidth != 0 || m_remoteHeight != 0
        || m_requestedRemoteWidth != 0 || m_requestedRemoteHeight != 0
        || m_remoteScaleFactor != 100 || m_requestedRemoteScaleFactor != 100
        || m_resizePending || m_resizeAppliedAwaitingFrame
        || m_scaleChangePending
        || !m_resizeMessage.isEmpty();
    m_remoteWidth = 0;
    m_remoteHeight = 0;
    m_requestedRemoteWidth = 0;
    m_requestedRemoteHeight = 0;
    m_remoteScaleFactor = 100;
    m_requestedRemoteScaleFactor = 100;
    m_resizePending = false;
    m_resizeAppliedAwaitingFrame = false;
    m_scaleChangePending = false;
    m_resizeMessage.clear();
    if (changed)
        emit resizeStateChanged();
}

void SessionController::setRemoteResolution(const int width, const int height)
{
    if (m_remoteWidth == width && m_remoteHeight == height)
        return;
    m_remoteWidth = width;
    m_remoteHeight = height;
    emit resizeStateChanged();
}

void SessionController::setResizeState(const bool pending, const QString &message)
{
    if (m_resizePending == pending && m_resizeMessage == message)
        return;
    m_resizePending = pending;
    m_resizeMessage = message;
    emit resizeStateChanged();
}

void SessionController::setNetworkMessage(const QString &message)
{
    if (m_networkMessage == message)
        return;
    m_networkMessage = message;
    emit networkMessageChanged();
}

void SessionController::resetNetworkQuality()
{
    m_networkQuality.reset();
    setNetworkMessage({});
}

} // namespace remote
