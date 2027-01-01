#pragma once

#include "core/ConnectionProfileModel.h"
#include "core/ClipboardPayload.h"
#include "core/FramePacer.h"
#include "core/NetworkQualityMonitor.h"
#include "rdp/FreeRdpBackend.h"
#include "security/CredentialStore.h"
#include "security/CertificateTrustStore.h"

#include <QAbstractItemModel>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSettings>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

namespace remote {

class SessionControllerTest;

class SessionController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SessionController)
    QML_UNCREATABLE("SessionController is provided by the application")
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString stateLabel READ stateLabel NOTIFY stateChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString storageMessage READ storageMessage NOTIFY storageMessageChanged)
    Q_PROPERTY(QString activeHost READ activeHost NOTIFY activeHostChanged)
    Q_PROPERTY(bool active READ active NOTIFY stateChanged)
    Q_PROPERTY(bool sessionVisible READ sessionVisible NOTIFY stateChanged)
    Q_PROPERTY(bool keyboardCaptured READ keyboardCaptured WRITE setKeyboardCaptured NOTIFY keyboardCapturedChanged)
    Q_PROPERTY(bool credentialBusy READ credentialBusy NOTIFY credentialBusyChanged)
    Q_PROPERTY(bool credentialStoreAvailable READ credentialStoreAvailable NOTIFY credentialStoreAvailableChanged)
    Q_PROPERTY(bool nativeKeychain READ nativeKeychain CONSTANT)
    Q_PROPERTY(QAbstractItemModel *profiles READ profiles CONSTANT)
    Q_PROPERTY(int profileCount READ profileCount NOTIFY profileCountChanged)
    Q_PROPERTY(int remoteWidth READ remoteWidth NOTIFY resizeStateChanged)
    Q_PROPERTY(int remoteHeight READ remoteHeight NOTIFY resizeStateChanged)
    Q_PROPERTY(int remoteScaleFactor READ remoteScaleFactor NOTIFY resizeStateChanged)
    Q_PROPERTY(bool compatibilityScaling READ compatibilityScaling CONSTANT)
    Q_PROPERTY(bool resizePending READ resizePending NOTIFY resizeStateChanged)
    Q_PROPERTY(QString resizeMessage READ resizeMessage NOTIFY resizeStateChanged)
    Q_PROPERTY(QString networkMessage READ networkMessage NOTIFY networkMessageChanged)

public:
    enum class State {
        Idle,
        Connecting,
        CertificateReview,
        Connected,
        Reconnecting,
        Disconnecting,
        Failed
    };
    Q_ENUM(State)

    explicit SessionController(QObject *parent = nullptr);

    [[nodiscard]] State state() const { return m_state; }
    [[nodiscard]] QString stateLabel() const;
    [[nodiscard]] QString errorMessage() const { return m_errorMessage; }
    [[nodiscard]] QString storageMessage() const { return m_storageMessage; }
    [[nodiscard]] QString activeHost() const { return m_activeHost; }
    [[nodiscard]] bool active() const { return m_state == State::Connected; }
    [[nodiscard]] bool sessionVisible() const
    {
        return m_state == State::Connected || m_state == State::Reconnecting
            || m_reconnectInProgress;
    }
    [[nodiscard]] bool keyboardCaptured() const { return m_keyboardCaptured; }
    [[nodiscard]] bool credentialBusy() const { return m_credentialBusy; }
    [[nodiscard]] bool credentialStoreAvailable() const { return m_storeAvailable; }
    bool nativeKeychain() const;
    Q_INVOKABLE void openKeychain();
    [[nodiscard]] QAbstractItemModel *profiles() { return &m_profiles; }
    [[nodiscard]] int profileCount() const { return m_profiles.count(); }
    [[nodiscard]] int remoteWidth() const { return m_remoteWidth; }
    [[nodiscard]] int remoteHeight() const { return m_remoteHeight; }
    [[nodiscard]] int remoteScaleFactor() const { return m_remoteScaleFactor; }
    [[nodiscard]] bool compatibilityScaling() const { return m_compatibilityScaling; }
    [[nodiscard]] bool resizePending() const { return m_resizePending; }
    [[nodiscard]] QString resizeMessage() const { return m_resizeMessage; }
    [[nodiscard]] QString networkMessage() const { return m_networkMessage; }

    Q_INVOKABLE void connectToHost(const QString &host, int port, const QString &username,
                                   const QString &password, const QString &domain,
                                   bool rememberConnection, const QString &profileId,
                                   int width, int height, int desktopScaleFactor);
    Q_INVOKABLE void disconnectFromHost();
    Q_INVOKABLE void respondToCertificate(bool accept);
    Q_INVOKABLE void setKeyboardCaptured(bool captured);
    Q_INVOKABLE void requestRemoteResize(int width, int height);
    Q_INVOKABLE void requestRemoteDisplay(int width, int height,
                                          int desktopScaleFactor);
    Q_INVOKABLE void sendWinD();
    Q_INVOKABLE void sendCtrlAltDelete();
    Q_INVOKABLE void sendText(const QString &text);
    Q_INVOKABLE void sendRemoteKey(int qtKey);
    Q_INVOKABLE void selectProfile(const QString &profileId);
    Q_INVOKABLE void removeProfile(const QString &profileId);

    void sendKey(int qtKey, bool pressed, bool autoRepeat, const QString &text);
    void sendPointer(quint16 flags, quint16 x, quint16 y);
    void restoreInputFocus();

signals:
    void stateChanged();
    void errorMessageChanged();
    void storageMessageChanged();
    void passwordSaveFailed();
    void activeHostChanged();
    void frameReady(const QImage &frame);
    void keyboardCapturedChanged();
    void credentialBusyChanged();
    void credentialStoreAvailableChanged();
    void profileCountChanged();
    void resizeStateChanged();
    void networkMessageChanged();
    void remoteCursorImage(const QImage &image, int hotX, int hotY);
    void remoteCursorHidden();
    void remoteCursorDefault();
    void certificateChallenge(const QString &host, int port,
                              const QString &fingerprint, bool changed);
    void profileSelected(const QString &id, const QString &host, int port,
                         const QString &username, const QString &domain,
                         bool hasStoredPassword);
    void profileSaved(const QString &id, bool hasStoredPassword);
    void profileCredentialStateChanged(const QString &id, bool hasStoredPassword);
    void profileRemoved(const QString &id);
    void passwordInputConsumed();
    void endpointNormalized(const QString &host, int port);

private:
    friend class SessionControllerTest;

    static constexpr qsizetype kMaximumPasswordBytes = 2560;

    void startBackend(ConnectionRequest request, bool inputPasswordProvided);
    void finishSuccessfulConnection();
    void clearPendingConnection();
    void startCredentialRemoval(const QString &profileId);
    [[nodiscard]] bool hasPendingCredentialWrite(const QString &profileId) const;
    [[nodiscard]] QString credentialFailureMessage(const CredentialResult &result,
                                                   const QString &operation) const;
    void setState(State state);
    void setErrorMessage(const QString &message);
    void setStorageMessage(const QString &message);
    void setActiveHost(const QString &host);
    void setCredentialBusy(bool busy);
    void refreshCredentialBusy();
    void handleFramePacerDecision(quint64 attemptId,
                                  const FramePacer::Decision &decision);
    void deliverLatestFrame(quint64 attemptId);
    void stopFramePacing();
    void resetRemoteResolutionState();
    void setRemoteResolution(int width, int height);
    void setResizeState(bool pending, const QString &message);
    void setNetworkMessage(const QString &message);
    void resetNetworkQuality();
    void clearPendingCertificate();
    void synchronizeLocalClipboard();

    QSettings m_settings;
    CertificateTrustStore m_certificateTrust;
    ConnectionProfileModel m_profiles;
    SystemCredentialStore m_credentials;
    // Keep the CONSTANT checkbox promise stable, even if a service appears later.
    bool m_storeAvailable = false;
    FreeRdpBackend m_backend;
    FramePacer m_framePacer;
    QTimer m_framePacerTimer;
    QTimer m_resizeTimeout;
    quint64 m_frameTimerAttemptId = 0;
    FramePacer::Ticket m_frameTimerTicket = 0;

    State m_state = State::Idle;
    QString m_errorMessage;
    QString m_storageMessage;
    QString m_activeHost;
    bool m_keyboardCaptured = true;
    bool m_localControlHeld = false;
    bool m_credentialBusy = false;
    int m_remoteWidth = 0;
    int m_remoteHeight = 0;
    int m_remoteScaleFactor = 100;
    int m_requestedRemoteWidth = 0;
    int m_requestedRemoteHeight = 0;
    int m_requestedRemoteScaleFactor = 100;
    bool m_resizePending = false;
    bool m_resizeAppliedAwaitingFrame = false;
    bool m_scaleChangePending = false;
    bool m_compatibilityScaling = true;
    QString m_resizeMessage;
    NetworkQualityMonitor m_networkQuality;
    QString m_networkMessage;
    ClipboardPayload m_lastClipboard;
    quint32 m_reconnectAttempt = 0;
    quint32 m_reconnectMaximumAttempts = 0;
    bool m_reconnectInProgress = false;

    quint64 m_currentAttemptId = 0;
    quint64 m_disconnectingAttemptId = 0;
    quint64 m_nextCredentialOperationId = 0;
    quint64 m_pendingReadOperationId = 0;
    QString m_pendingReadProfileId;

    ConnectionProfile m_pendingProfile;
    quint32 m_pendingWidth = 1600;
    quint32 m_pendingHeight = 900;
    quint32 m_pendingDesktopScaleFactor = 100;
    QString m_existingProfileId;
    QString m_passwordToSave;
    bool m_shouldSaveProfile = false;

    quint64 m_pendingCertificateAttemptId = 0;
    QString m_pendingCertificateHost;
    quint16 m_pendingCertificatePort = 0;
    QString m_pendingCertificateFingerprint;

    struct PendingCredentialWrite {
        QString profileId;
    };
    QHash<quint64, PendingCredentialWrite> m_pendingCredentialWrites;
    QHash<quint64, QString> m_pendingCredentialRemovals;
    QSet<QString> m_profilesAwaitingCredentialRemoval;
};

} // namespace remote
