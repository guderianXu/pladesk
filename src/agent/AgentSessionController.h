#pragma once

#include "agent/AgentAccountController.h"
#include "agent/AgentSessionHandshake.h"
#include "agent/AgentTransport.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QTimer>

#include <memory>

namespace remote::agent {

class AgentSessionTransport : public QObject {
    Q_OBJECT
  public:
    using QObject::QObject;
    [[nodiscard]] virtual AgentTransport *nativeTransport() const noexcept = 0;
    virtual bool start(const std::vector<AgentIceServer> &ice) = 0;
    virtual bool setRemoteDescription(QString type, QString sdp) = 0;
    virtual bool addRemoteCandidate(QString candidate, QString mid) = 0;
    virtual bool setSessionKey(QByteArray key) = 0;
    virtual void close() = 0;
  signals:
    void stateChanged(remote::agent::AgentTransport::State state);
    void localDescription(QString type, QString sdp);
    void localCandidate(QString candidate, QString mid);
    void errorOccurred(QString error);
};

// C++ test seam. Production delegates each operation to AgentApiClient and
// adapts AgentTransport without exposing credentials to QML.
class AgentSessionBackend : public QObject {
    Q_OBJECT
  public:
    using QObject::QObject;
    virtual void iceConfig(QByteArray deviceToken, quint64 operation) = 0;
    virtual void incomingSessions(QByteArray deviceToken, quint64 operation) = 0;
    virtual void createSession(QByteArray deviceToken, QJsonObject body, quint64 operation) = 0;
    virtual void session(QByteArray deviceToken, QString id, quint64 operation) = 0;
    virtual void answerSession(QByteArray deviceToken, QString id, QJsonObject body,
                               quint64 operation) = 0;
    virtual void candidates(QByteArray deviceToken, QString id, QJsonObject body,
                            quint64 operation) = 0;
    virtual void cancel(QByteArray deviceToken, QString id, quint64 operation) = 0;
    [[nodiscard]] virtual AgentSessionTransport *createTransport(AgentPeerRole role,
                                                                 QObject *parent) = 0;
  signals:
    void requestFinished(quint64 operation, remote::agent::AgentApiResult result);
};

class AgentSessionController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(bool active READ active NOTIFY stateChanged)
    Q_PROPERTY(bool incomingRequest READ incomingRequest NOTIFY stateChanged)
    Q_PROPERTY(bool reconnecting READ reconnecting NOTIFY stateChanged)
    Q_PROPERTY(bool failed READ failed NOTIFY stateChanged)
    Q_PROPERTY(QString peerDeviceId READ peerDeviceId NOTIFY peerChanged)
    Q_PROPERTY(QString peerDeviceName READ peerDeviceName NOTIFY peerChanged)
    Q_PROPERTY(Role role READ role NOTIFY stateChanged)
    Q_PROPERTY(bool allowRemoteAccess READ allowRemoteAccess WRITE setAllowRemoteAccess NOTIFY
                   allowRemoteAccessChanged)
  public:
    enum State {
        Idle,
        Preparing,
        Offering,
        WaitingForPeer,
        IncomingRequest,
        Connecting,
        Connected,
        Reconnecting,
        Failed
    };
    Q_ENUM(State)
    enum Role { None, Controller, Controlled };
    Q_ENUM(Role)

    explicit AgentSessionController(AgentAccountController *account,
                                    AgentSessionBackend *backend = nullptr,
                                    QObject *parent = nullptr);
    ~AgentSessionController() override;
    [[nodiscard]] State state() const noexcept;
    [[nodiscard]] QString status() const;
    [[nodiscard]] QString errorMessage() const;
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] bool incomingRequest() const noexcept;
    [[nodiscard]] bool reconnecting() const noexcept;
    [[nodiscard]] bool failed() const noexcept;
    [[nodiscard]] QString peerDeviceId() const;
    [[nodiscard]] QString peerDeviceName() const;
    [[nodiscard]] Role role() const noexcept;
    [[nodiscard]] bool allowRemoteAccess() const noexcept;
    void setAllowRemoteAccess(bool allowed);
    [[nodiscard]] bool incomingPollingEnabled() const noexcept {
        return m_incomingPollingEnabled;
    }
    void setIncomingPollingEnabled(bool enabled);
    Q_INVOKABLE void connectToDevice(const QString &id);
    Q_INVOKABLE void acceptIncoming();
    Q_INVOKABLE void rejectIncoming();
    void acceptIncoming(const QString &id);
    void rejectIncoming(const QString &id);
    Q_INVOKABLE void disconnect();
  signals:
    void stateChanged();
    void statusChanged();
    void errorMessageChanged();
    void peerChanged();
    void allowRemoteAccessChanged();
    // C++ handoff only. QML receives no transport or secret-bearing object.
    void authenticatedTransportReady(remote::agent::AgentTransport *transport,
                                     remote::agent::AgentPeerRole role, quint64 generation);

  private:
    enum class Operation { Ice, Create, Poll, Incoming, Answer, Candidates, Cancel };
    struct Pending {
        Operation operation;
        quint64 generation;
    };
    struct ParsedSession;
    void setState(State state, QString status = {});
    void fail(QString error, bool retryable = false);
    void beginController();
    void beginControlled();
    void sendOffer(const QString &sdp);
    void sendAnswer(const QString &sdp);
    void pollSession();
    void pollIncoming();
    void handleResult(quint64 operation, AgentApiResult result);
    void handleTransportState(AgentTransport::State state);
    void scheduleReconnect(QString reason);
    void handleCandidate(QString candidate, QString mid);
    void flushPendingCandidates();
    void applyRemoteCandidates(const ParsedSession &session);
    void teardown(bool cancelRemote);
    quint64 request(Operation operation);
    [[nodiscard]] bool credentials();
    [[nodiscard]] static bool parseIce(const QJsonObject &body, std::vector<AgentIceServer> *out);
    [[nodiscard]] static bool parseSession(const QJsonObject &body, ParsedSession *out,
                                           QString *error);
    [[nodiscard]] static bool validId(QStringView value) noexcept;
    [[nodiscard]] static QByteArray decodeKey(const QJsonValue &value, int size);

    AgentAccountController *m_account = nullptr;
    AgentSessionBackend *m_backend = nullptr;
    AgentSessionTransport *m_transport = nullptr;
    AgentLocalEnrollment m_credentials;
    std::unique_ptr<AgentSessionHandshake> m_handshake;
    QTimer m_pollTimer;
    QTimer m_incomingTimer;
    QTimer m_offerTimeout;
    QTimer m_reconnectTimer;
    QHash<quint64, Pending> m_pending;
    QSet<QString> m_sentCandidates;
    QSet<QString> m_receivedCandidates;
    QList<QPair<QString, QString>> m_pendingLocalCandidates;
    QString m_sessionId;
    QString m_peerId;
    QString m_peerName;
    QByteArray m_peerPublicKey;
    QJsonObject m_incomingBody;
    std::vector<AgentIceServer> m_ice;
    State m_state = Idle;
    Role m_role = None;
    QString m_status;
    QString m_error;
    quint64 m_generation = 1;
    quint64 m_nextOperation = 1;
    int m_retries = 0;
    // Enrollment establishes trust in the devices on this account. Keep unattended
    // access on by default; the dashboard switch can still disable it for this run.
    bool m_allowRemoteAccess = true;
    bool m_incomingPollingEnabled = true;
};

} // namespace remote::agent
