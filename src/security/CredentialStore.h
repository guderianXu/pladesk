#pragma once

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QtGlobal>

namespace remote {

enum class CredentialStatus {
    Ok,
    NotFound,
    AccessDenied,
    Unavailable,
    IdentityMismatch,
    BackendError,
};

struct CredentialResult {
    CredentialStatus status = CredentialStatus::BackendError;
    QString secret;
    QString detail;

    [[nodiscard]] bool ok() const noexcept { return status == CredentialStatus::Ok; }
};

class CredentialStore : public QObject {
    Q_OBJECT

public:
    explicit CredentialStore(QObject *parent = nullptr);
    ~CredentialStore() override;

    [[nodiscard]] virtual bool isAvailable() const = 0;

    virtual void read(const QString &profileId, const QByteArray &identityBinding,
                      quint64 operationId) = 0;
    virtual void write(const QString &profileId, const QByteArray &identityBinding,
                       const QString &secret, quint64 operationId) = 0;
    virtual void remove(const QString &profileId, quint64 operationId) = 0;

signals:
    void readFinished(const QString &profileId, quint64 operationId, remote::CredentialResult result);
    void writeFinished(const QString &profileId, quint64 operationId, remote::CredentialResult result);
    void removeFinished(const QString &profileId, quint64 operationId, remote::CredentialResult result);
};

class QtKeychainCredentialStore final : public CredentialStore {
    Q_OBJECT

public:
    explicit QtKeychainCredentialStore(QObject *parent = nullptr);

    [[nodiscard]] bool isAvailable() const override;

    void read(const QString &profileId, const QByteArray &identityBinding,
              quint64 operationId) override;
    void write(const QString &profileId, const QByteArray &identityBinding,
               const QString &secret, quint64 operationId) override;
    void remove(const QString &profileId, quint64 operationId) override;
};

} // namespace remote

Q_DECLARE_METATYPE(remote::CredentialResult)
