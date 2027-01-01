#include "security/CredentialStore.h"

#include "security/PasswordManager.h"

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

CredentialStatus mapStatus(passwords::Status status)
{
    switch (status) {
    case passwords::Status::Ok: return CredentialStatus::Ok;
    case passwords::Status::NotFound: return CredentialStatus::NotFound;
    case passwords::Status::AccessDenied: return CredentialStatus::AccessDenied;
    case passwords::Status::Unavailable: return CredentialStatus::Unavailable;
    case passwords::Status::BackendError: return CredentialStatus::BackendError;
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

} // namespace

CredentialStore::CredentialStore(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<CredentialResult>();
}

CredentialStore::~CredentialStore() = default;

SystemCredentialStore::SystemCredentialStore(QObject *parent)
    : CredentialStore(parent)
{
}

bool SystemCredentialStore::isAvailable() const
{
    return passwords::isAvailable();
}

void SystemCredentialStore::read(const QString &profileId,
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
#ifndef REMOTE_PLANUX_KEYCHAIN
    if (!isAvailable()) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::Unavailable,
                    defaultDetail(CredentialStatus::Unavailable));
        return;
    }
#endif

    passwords::submit(this, passwords::Operation::Read, kCredentialService, profileId, {},
                      [this, profileId, identityBinding, operationId](passwords::Result reply) {
        const auto status = mapStatus(reply.status);
        CredentialResult result{status, {}, defaultDetail(status)};
        if (result.ok())
            result = parsePayload(reply.data, identityBinding);
        clearBytes(reply.data);
        emit readFinished(profileId, operationId, std::move(result));
    });
}

void SystemCredentialStore::write(const QString &profileId,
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
#ifndef REMOTE_PLANUX_KEYCHAIN
    if (!isAvailable()) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::Unavailable,
                    defaultDetail(CredentialStatus::Unavailable));
        return;
    }
#endif

    passwords::submit(this, passwords::Operation::Write, kCredentialService, profileId, std::move(payload),
                      [this, profileId, operationId](passwords::Result reply) {
        const auto status = mapStatus(reply.status);
        CredentialResult result{status, {}, defaultDetail(status)};
        emit writeFinished(profileId, operationId, std::move(result));
    });
}

void SystemCredentialStore::remove(const QString &profileId, quint64 operationId)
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
#ifndef REMOTE_PLANUX_KEYCHAIN
    if (!isAvailable()) {
        postFailure(this, emitResult, profileId, operationId, CredentialStatus::Unavailable,
                    defaultDetail(CredentialStatus::Unavailable));
        return;
    }
#endif

    passwords::submit(this, passwords::Operation::Remove, kCredentialService, profileId, {},
                      [this, profileId, operationId](passwords::Result reply) {
        const auto status = mapStatus(reply.status);
        CredentialResult result{status, {}, defaultDetail(status)};
        emit removeFinished(profileId, operationId, std::move(result));
    });
}

} // namespace remote
