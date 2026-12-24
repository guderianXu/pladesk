#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QMetaType>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSslCertificate>
#include <QString>
#include <QUrl>

namespace remote::agent {

struct AgentApiResult {
    int status = 0;
    QJsonObject body;
    QString error;

    [[nodiscard]] bool ok() const noexcept {
        return status >= 200 && status < 300 && error.isEmpty();
    }
};

class AgentApiClient final : public QObject {
    Q_OBJECT

  public:
    explicit AgentApiClient(QObject *parent = nullptr);

    [[nodiscard]] QUrl endpoint() const noexcept;
    [[nodiscard]] bool setEndpoint(const QUrl &endpoint, QString *error = nullptr);
    [[nodiscard]] bool setTrustedCaCertificate(const QByteArray &pem, QString *error = nullptr);

    quint64 probeServer(QString expectedServerId = {});
    quint64 setupStatus(QString expectedServerId = {});
    quint64 initializeOwner(QString username, QString password, QString setupCode);
    quint64 login(QString username, QString password);
    quint64 logout(const QByteArray &ownerToken);
    quint64 devices(const QByteArray &ownerToken);
    quint64 enroll(const QByteArray &ownerToken, const QJsonObject &device);
    quint64 renameDevice(const QByteArray &ownerToken, QString deviceId, QString displayName);
    quint64 revokeDevice(const QByteArray &ownerToken, QString deviceId);
    quint64 heartbeat(const QByteArray &deviceToken, const QJsonObject &capabilities);
    quint64 iceConfig(const QByteArray &deviceToken);
    quint64 incomingSessions(const QByteArray &deviceToken);
    quint64 createSession(const QByteArray &deviceToken, const QJsonObject &offer);
    quint64 session(const QByteArray &deviceToken, QString sessionId);
    quint64 answerSession(const QByteArray &deviceToken, QString sessionId,
                          const QJsonObject &answer);
    quint64 addCandidates(const QByteArray &deviceToken, QString sessionId,
                          const QJsonObject &candidates);
    quint64 cancelSession(const QByteArray &deviceToken, QString sessionId);

  signals:
    void requestFinished(quint64 requestId, const QString &operation,
                         remote::agent::AgentApiResult result);

  private:
    quint64 send(QByteArray method, QString path, QByteArray authorization, QJsonObject body = {},
                 QString operation = {}, QString expectedServerId = {});
    [[nodiscard]] static bool validSessionId(QStringView id) noexcept;
    [[nodiscard]] static bool validDeviceId(QStringView id) noexcept;
    [[nodiscard]] static bool validDisplayName(QStringView name) noexcept;

    QNetworkAccessManager m_network;
    QUrl m_endpoint;
    QList<QSslCertificate> m_additionalCaCertificates;
    quint64 m_nextRequestId = 1;
};

} // namespace remote::agent

Q_DECLARE_METATYPE(remote::agent::AgentApiResult)
