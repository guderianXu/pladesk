#include "security/CredentialStore.h"

#include <qt6keychain/keychain.h>

#include <QMetaObject>
#include <QUuid>

#include <utility>

namespace remote {
namespace {

constexpr auto kCredentialService = "com.remote.rdp.credentials";
constexpr auto kCredentialPayloadMagic = "RDP1";
constexpr qsizetype kBindingSize = 32;
constexpr qsizetype kMaximumCredentialPayload = 2560;

void clearBytes(QByteArray &bytes)
{
    if (!bytes.isEmpty())
        bytes.fill('\0');
    bytes.clear();
    bytes.squeeze();
}

[[nodiscard]] bool isValidProfileId(const QString &profileId)
{
    const QUuid uuid(profileId);
    return !uuid.isNull() && uuid.toString(QUuid::WithoutBraces) == profileId;
}

[[nodiscard]] CredentialStatus mapStatus(QKeychain::Error error)
{
    switch (error) {
    case QKeychain::NoError:
        return CredentialStatus::Ok;
    case QKeychain::EntryNotFound:
        return CredentialStatus::NotFound;
    case QKeychain::AccessDeniedByUser:
    case QKeychain::AccessDenied:
        return CredentialStatus::AccessDenied;
    case QKeychain::NoBackendAvailable:
    case QKeychain::NotImplemented:
        return CredentialStatus::Unavailable;
    case QKeychain::CouldNotDeleteEntry:
    case QKeychain::OtherError:
        return CredentialStatus::BackendError;
    }

    return CredentialStatus::BackendError;
}

[[nodiscard]] QString defaultDetail(CredentialStatus status)
{
    switch (status) {
    case CredentialStatus::Ok:
        return {};
    case CredentialStatus::NotFound:
        return QStringLiteral("此连接没有已保存的凭据。");
    case CredentialStatus::AccessDenied:
        return QStringLiteral("系统拒绝访问凭据库。");
    case CredentialStatus::Unavailable:
        return QStringLiteral("没有可用的安全系统凭据库。");
    case CredentialStatus::IdentityMismatch:
        return QStringLiteral("已保存凭据与当前连接信息不匹配。");
    case CredentialStatus::BackendError:
        return QStringLiteral("系统凭据库操作失败。");
    }

    return QStringLiteral("系统凭据库操作失败。");
}

[[nodiscard]] bool isValidBinding(const QByteArray &binding)
{
    return binding.size() == kBindingSize;
}

[[nodiscard]] QByteArray makePayload(const QByteArray &binding, const QString &secret)
{
    QByteArray payload(kCredentialPayloadMagic, 4);
    payload += binding;
    payload += secret.toUtf8();
    return payload;
}

[[nodiscard]] CredentialResult parsePayload(const QByteArray &payload,
                                            const QByteArray &expectedBinding)
{
    const QByteArrayView payloadView(payload);
    if (payload.size() < 4 + kBindingSize
        || payloadView.first(4) != QByteArrayView(kCredentialPayloadMagic, 4)) {
        return {.status = CredentialStatus::IdentityMismatch,
                .secret = {},
                .detail = defaultDetail(CredentialStatus::IdentityMismatch)};
    }

    const QByteArray storedBinding = payload.sliced(4, kBindingSize);
    if (storedBinding != expectedBinding) {
        return {.status = CredentialStatus::IdentityMismatch,
                .secret = {},
                .detail = defaultDetail(CredentialStatus::IdentityMismatch)};
    }

    return {.status = CredentialStatus::Ok,
            .secret = QString::fromUtf8(payload.sliced(4 + kBindingSize)),
            .detail = {}};
}

[[nodiscard]] CredentialResult resultForJob(const QKeychain::Job &job)
{
    const auto status = mapStatus(job.error());
    const QString backendDetail = job.errorString().trimmed();
    return {
        .status = status,
        .secret = {},
        .detail = backendDetail.isEmpty() ? defaultDetail(status) : backendDetail,
    };
}

template<typename FinishedCallback>
void postFailure(QObject *context, FinishedCallback callback, const QString &profileId,
                 quint64 operationId, CredentialStatus status, const QString &detail)
{
    QMetaObject::invokeMethod(
        context,
        [callback = std::move(callback), profileId, operationId, status, detail] {
            callback(profileId, operationId,
                     CredentialResult{.status = status, .secret = {}, .detail = detail});
        },
        Qt::QueuedConnection);
}

template<typename Job>
void configureJob(Job &job, const QString &profileId)
{
    job.setKey(profileId);
    job.setInsecureFallback(false);
}

} // namespace

CredentialStore::CredentialStore(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<CredentialResult>();
}

CredentialStore::~CredentialStore() = default;

QtKeychainCredentialStore::QtKeychainCredentialStore(QObject *parent)
    : CredentialStore(parent)
{
}

bool QtKeychainCredentialStore::isAvailable() const
{
    return QKeychain::isAvailable();
}

void QtKeychainCredentialStore::read(const QString &profileId,
                                     const QByteArray &identityBinding,
                                     quint64 operationId)
{
    const auto emitResult = [this](const QString &id, quint64 idForOperation,
                                   CredentialResult result) {
        emit readFinished(id, idForOperation, std::move(result));
    };

    if (!isValidProfileId(profileId)) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::BackendError,
                    QStringLiteral("凭据配置标识无效。"));
        return;
    }
    if (!isValidBinding(identityBinding)) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::BackendError,
                    QStringLiteral("凭据身份绑定无效。"));
        return;
    }
    if (!isAvailable()) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::Unavailable,
                    defaultDetail(CredentialStatus::Unavailable));
        return;
    }

    auto *job = new QKeychain::ReadPasswordJob(QString::fromLatin1(kCredentialService), this);
    configureJob(*job, profileId);
    connect(job, &QKeychain::Job::finished, this,
            [this, job, profileId, identityBinding, operationId](QKeychain::Job *) {
                CredentialResult result = resultForJob(*job);
                if (result.ok())
                    result = parsePayload(job->binaryData(), identityBinding);
                emit readFinished(profileId, operationId, std::move(result));
            });
    job->start();
}

void QtKeychainCredentialStore::write(const QString &profileId,
                                      const QByteArray &identityBinding,
                                      const QString &secret,
                                      quint64 operationId)
{
    const auto emitResult = [this](const QString &id, quint64 idForOperation,
                                   CredentialResult result) {
        emit writeFinished(id, idForOperation, std::move(result));
    };

    if (!isValidProfileId(profileId)) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::BackendError,
                    QStringLiteral("凭据配置标识无效。"));
        return;
    }
    if (!isValidBinding(identityBinding)) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::BackendError,
                    QStringLiteral("凭据身份绑定无效。"));
        return;
    }
    QByteArray payload = makePayload(identityBinding, secret);
    if (payload.size() > kMaximumCredentialPayload) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::BackendError,
                    QStringLiteral("凭据过大，无法保存到系统凭据库。"));
        return;
    }
    if (!isAvailable()) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::Unavailable,
                    defaultDetail(CredentialStatus::Unavailable));
        return;
    }

    auto *job = new QKeychain::WritePasswordJob(QString::fromLatin1(kCredentialService), this);
    configureJob(*job, profileId);
    job->setBinaryData(payload);
    clearBytes(payload);
    connect(job, &QKeychain::Job::finished, this,
            [this, job, profileId, operationId](QKeychain::Job *) {
                emit writeFinished(profileId, operationId, resultForJob(*job));
            });
    job->start();
}

void QtKeychainCredentialStore::remove(const QString &profileId, quint64 operationId)
{
    const auto emitResult = [this](const QString &id, quint64 idForOperation,
                                   CredentialResult result) {
        emit removeFinished(id, idForOperation, std::move(result));
    };

    if (!isValidProfileId(profileId)) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::BackendError,
                    QStringLiteral("凭据配置标识无效。"));
        return;
    }
    if (!isAvailable()) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::Unavailable,
                    defaultDetail(CredentialStatus::Unavailable));
        return;
    }

    auto *job = new QKeychain::DeletePasswordJob(QString::fromLatin1(kCredentialService), this);
    configureJob(*job, profileId);
    connect(job, &QKeychain::Job::finished, this,
            [this, job, profileId, operationId](QKeychain::Job *) {
                emit removeFinished(profileId, operationId, resultForJob(*job));
            });
    job->start();
}

} // namespace remote
