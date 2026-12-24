#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QString>

namespace remote::agent {

struct AgentEnrollmentSecret {
    QString serverId;
    QString deviceId;
    QByteArray identityPrivateKey;
    QByteArray deviceToken;
};

enum class AgentVaultStatus { Ok, NotFound, AccessDenied, Unavailable, Corrupt, BackendError };

struct AgentVaultResult {
    AgentVaultStatus status = AgentVaultStatus::BackendError;
    AgentEnrollmentSecret enrollment;
    QString detail;

    [[nodiscard]] bool ok() const noexcept {
        return status == AgentVaultStatus::Ok;
    }
};

class AgentIdentityVault final : public QObject {
    Q_OBJECT

  public:
    explicit AgentIdentityVault(QObject *parent = nullptr);

    [[nodiscard]] bool isAvailable() const;
    void load(const QString &serverId, quint64 operationId);
    void save(AgentEnrollmentSecret enrollment, quint64 operationId);
    void remove(const QString &serverId, quint64 operationId);

  signals:
    void loadFinished(const QString &serverId, quint64 operationId,
                      remote::agent::AgentVaultResult result);
    void saveFinished(const QString &serverId, quint64 operationId,
                      remote::agent::AgentVaultResult result);
    void removeFinished(const QString &serverId, quint64 operationId,
                        remote::agent::AgentVaultResult result);
};

} // namespace remote::agent

Q_DECLARE_METATYPE(remote::agent::AgentVaultResult)
