#pragma once

#include "agent/AgentApiClient.h"
#include "agent/AgentDeviceModel.h"
#include "agent/AgentIdentityVault.h"

#include <QHash>
#include <QObject>
#include <QTimer>

#include <optional>

class QSettings;

namespace remote::agent {

// Deliberately not a Q_PROPERTY/Q_INVOKABLE: this is a C++-only handoff to
// AgentSessionController. Callers must erase their copy after use.
struct AgentLocalEnrollment {
    QString serverId;
    QString deviceId;
    QByteArray deviceToken;
    QByteArray identityPrivateKey;
};

// Small seam used by focused tests. The production implementation delegates to
// AgentIdentityVault and never writes credentials to QSettings.
class AgentCredentialStore : public QObject {
    Q_OBJECT
  public:
    using QObject::QObject;
    [[nodiscard]] virtual bool isAvailable() const = 0;
    virtual void load(const QString &serverId, quint64 operationId) = 0;
    virtual void save(AgentEnrollmentSecret enrollment, quint64 operationId) = 0;

  signals:
    void loadFinished(const QString &serverId, quint64 operationId,
                      remote::agent::AgentVaultResult result);
    void saveFinished(const QString &serverId, quint64 operationId,
                      remote::agent::AgentVaultResult result);
};

class AgentAccountController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString endpoint READ endpoint NOTIFY endpointChanged)
    Q_PROPERTY(QString username READ username NOTIFY usernameChanged)
    Q_PROPERTY(QString serverId READ serverId NOTIFY serverIdChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(bool signedIn READ signedIn NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool setupRequired READ setupRequired NOTIFY setupRequiredChanged)
    Q_PROPERTY(bool canRefresh READ canRefresh NOTIFY stateChanged)
    Q_PROPERTY(bool canAddThisComputer READ canAddThisComputer NOTIFY stateChanged)
    Q_PROPERTY(bool localEnrolled READ localEnrolled NOTIFY localEnrollmentChanged)
    Q_PROPERTY(QString localDeviceId READ localDeviceId NOTIFY localEnrollmentChanged)
    Q_PROPERTY(bool localScreenCaptureAvailable READ localScreenCaptureAvailable CONSTANT)
    Q_PROPERTY(remote::agent::AgentDeviceModel *devices READ devices CONSTANT)

  public:
    enum State {
        SignedOut,
        Probing,
        SetupRequired,
        BindingOwner,
        SigningIn,
        SignedIn,
        Enrolling,
        Ready,
        AuthExpired,
        Error
    };
    Q_ENUM(State)

    explicit AgentAccountController(AgentApiClient *api = nullptr,
                                    AgentCredentialStore *credentialStore = nullptr,
                                    QSettings *settings = nullptr, QObject *parent = nullptr);
    ~AgentAccountController() override;

    [[nodiscard]] State state() const noexcept;
    [[nodiscard]] QString endpoint() const;
    [[nodiscard]] QString username() const;
    [[nodiscard]] QString serverId() const;
    [[nodiscard]] QString errorMessage() const;
    [[nodiscard]] bool signedIn() const noexcept;
    [[nodiscard]] bool busy() const noexcept;
    [[nodiscard]] bool setupRequired() const noexcept;
    [[nodiscard]] bool canRefresh() const noexcept;
    [[nodiscard]] bool canAddThisComputer() const noexcept;
    [[nodiscard]] bool localEnrolled() const noexcept;
    [[nodiscard]] QString localDeviceId() const;
    [[nodiscard]] bool localScreenCaptureAvailable() const;
    [[nodiscard]] AgentDeviceModel *devices() noexcept;
    [[nodiscard]] bool localEnrollment(AgentLocalEnrollment *enrollment) const;
    [[nodiscard]] AgentApiClient *sessionApiClient() const noexcept;
    void setPersistentDeviceHost(bool persistent);
    // Pure capability policy seam: callers never infer capture support from an OS label alone.
    [[nodiscard]] static QJsonObject capabilitiesForPlatform(QString platform,
                                                             QString sessionType = {});
    // Pure lease policy seam: signed-in enrolled computers keep advertising availability;
    // after sign-out only the already granted short lease may continue.
    [[nodiscard]] static bool heartbeatShouldContinue(bool hasValidDeviceCredential, bool signedIn,
                                                      QDateTime now, QDateTime leaseUntil) noexcept;

    Q_INVOKABLE void probe(const QString &endpoint);
    Q_INVOKABLE void bindOwner(const QString &username, QString password,
                               QString passwordConfirmation, QString setupCode);
    Q_INVOKABLE void signIn(const QString &username, QString password);
    Q_INVOKABLE void signOut();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void addThisComputer(const QString &displayName);
    Q_INVOKABLE void renameDevice(const QString &deviceId, const QString &displayName);
    Q_INVOKABLE void revokeDevice(const QString &deviceId);

  signals:
    void stateChanged();
    void endpointChanged();
    void usernameChanged();
    void serverIdChanged();
    void errorMessageChanged();
    void setupRequiredChanged();
    void localEnrollmentChanged();
    // Password input has been overwritten by the caller boundary and is never retained.
    void passwordInputConsumed();
    void setupSecretsConsumed();

  private:
    enum class Request {
        Probe,
        SetupStatus,
        SetupOwner,
        Login,
        Refresh,
        Enroll,
        Rename,
        Revoke,
        Logout,
        Heartbeat
    };
    struct PendingRequest {
        Request kind;
        quint64 generation;
    };
    struct PendingEnrollment {
        QByteArray privateKey;
        QByteArray deviceToken;
        QString displayName;
        QString deviceId;
        quint64 generation = 0;
    };

    void setState(State state);
    void setSetupRequired(bool required);
    void setError(QString message);
    void clearOwnerToken();
    void persistPublicSettings();
    void handleApiFinished(quint64 requestId, const QString &operation, AgentApiResult result);
    void handleVaultLoad(const QString &serverId, quint64 operationId, AgentVaultResult result);
    void handleVaultSave(const QString &serverId, quint64 operationId, AgentVaultResult result);
    void handleSuccessfulLogin(const AgentApiResult &result);
    void refreshDevices();
    void startHeartbeatLease();
    void sendHeartbeat();
    [[nodiscard]] QJsonObject currentCapabilities() const;
    void expireAuthentication();
    quint64 track(quint64 requestId, Request kind);
    [[nodiscard]] bool current(const PendingRequest &pending) const noexcept;
    [[nodiscard]] static bool validServerId(QStringView id) noexcept;
    [[nodiscard]] static bool validDeviceId(QStringView id) noexcept;
    [[nodiscard]] static bool validDisplayName(QStringView name) noexcept;
    [[nodiscard]] static bool validToken(const QByteArray &token) noexcept;
    [[nodiscard]] static QString platformName();
    [[nodiscard]] static QString platformSessionType();

    AgentApiClient *m_api = nullptr;
    AgentCredentialStore *m_credentialStore = nullptr;
    QSettings *m_settings = nullptr;
    AgentDeviceModel m_devices;
    QTimer m_refreshTimer;
    QTimer m_heartbeatTimer;
    QHash<quint64, PendingRequest> m_pendingRequests;
    std::optional<PendingEnrollment> m_pendingEnrollment;
    QByteArray m_ownerToken;
    QByteArray m_deviceToken;
    QByteArray m_devicePrivateKey;
    QString m_endpoint;
    QString m_username;
    QString m_serverId;
    QString m_errorMessage;
    bool m_setupRequired = false;
    bool m_persistentDeviceHost = false;
    QDateTime m_heartbeatLeaseUntil;
    State m_state = SignedOut;
    quint64 m_generation = 1;
    quint64 m_nextVaultOperation = 1;
    quint64 m_pendingEnrollmentVaultOperation = 0;
};

} // namespace remote::agent
