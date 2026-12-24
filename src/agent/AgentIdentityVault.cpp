#include "agent/AgentIdentityVault.h"

#include "security/PasswordManager.h"

#include <QMetaObject>

#include <algorithm>
#include <utility>

namespace remote::agent {
namespace {

constexpr auto Service = "io.remote.agent.identity.v1";
constexpr auto Magic = "AGT1";

void clear(QByteArray &bytes) {
    if (!bytes.isEmpty())
        bytes.fill('\0');
    bytes.clear();
    bytes.squeeze();
}

bool lowerHex(const QStringView value, const qsizetype size) {
    if (value.size() != size)
        return false;
    return std::all_of(value.begin(), value.end(), [](const QChar character) {
        return character.isDigit() ||
               (character >= QLatin1Char('a') && character <= QLatin1Char('f'));
    });
}

bool valid(const AgentEnrollmentSecret &value) {
    return lowerHex(value.serverId, 64) && lowerHex(value.deviceId, 32) &&
           value.identityPrivateKey.size() == 32 && value.deviceToken.size() >= 32 &&
           value.deviceToken.size() <= 128 && !value.deviceToken.contains(' ') &&
           !value.deviceToken.contains('\r') && !value.deviceToken.contains('\n');
}

QByteArray encode(const AgentEnrollmentSecret &value) {
    QByteArray result(Magic, 4);
    result += value.deviceId.toLatin1();
    result += value.identityPrivateKey;
    const auto size = static_cast<quint16>(value.deviceToken.size());
    result += static_cast<char>((size >> 8) & 0xff);
    result += static_cast<char>(size & 0xff);
    result += value.deviceToken;
    return result;
}

AgentVaultResult decode(const QString &serverId, QByteArray payload) {
    AgentVaultResult result;
    if (payload.size() < 70 || payload.first(4) != QByteArray(Magic, 4)) {
        result.status = AgentVaultStatus::Corrupt;
        result.detail = QStringLiteral("已保存的 Agent 设备身份无效。");
        clear(payload);
        return result;
    }
    const auto tokenSize = static_cast<quint16>(
        (static_cast<quint16>(static_cast<unsigned char>(payload.at(68))) << 8) |
        static_cast<unsigned char>(payload.at(69)));
    if (tokenSize < 32 || tokenSize > 128 || payload.size() != 70 + tokenSize) {
        result.status = AgentVaultStatus::Corrupt;
        result.detail = QStringLiteral("已保存的 Agent 设备身份长度无效。");
        clear(payload);
        return result;
    }
    result.enrollment.serverId = serverId;
    result.enrollment.deviceId = QString::fromLatin1(payload.sliced(4, 32));
    result.enrollment.identityPrivateKey = payload.sliced(36, 32);
    result.enrollment.deviceToken = payload.sliced(70, tokenSize);
    result.status = valid(result.enrollment) ? AgentVaultStatus::Ok : AgentVaultStatus::Corrupt;
    if (!result.ok()) {
        clear(result.enrollment.identityPrivateKey);
        clear(result.enrollment.deviceToken);
        result.detail = QStringLiteral("已保存的 Agent 设备身份校验失败。");
    }
    clear(payload);
    return result;
}

AgentVaultStatus mapStatus(passwords::Status status)
{
    switch (status) {
    case passwords::Status::Ok: return AgentVaultStatus::Ok;
    case passwords::Status::NotFound: return AgentVaultStatus::NotFound;
    case passwords::Status::AccessDenied: return AgentVaultStatus::AccessDenied;
    case passwords::Status::Unavailable: return AgentVaultStatus::Unavailable;
    case passwords::Status::BackendError: return AgentVaultStatus::BackendError;
    }
    return AgentVaultStatus::BackendError;
}

template <typename Callback>
void post(QObject *context, Callback callback, QString serverId, quint64 operationId,
          AgentVaultResult result) {
    QMetaObject::invokeMethod(
        context,
        [callback = std::move(callback), serverId = std::move(serverId), operationId,
         result = std::move(result)]() mutable {
            callback(serverId, operationId, std::move(result));
        },
        Qt::QueuedConnection);
}

} // namespace

AgentIdentityVault::AgentIdentityVault(QObject *parent) : QObject(parent) {
    qRegisterMetaType<AgentVaultResult>();
}

bool AgentIdentityVault::isAvailable() const {
    return passwords::isAvailable();
}

void AgentIdentityVault::load(const QString &serverId, const quint64 operationId) {
    const auto emitResult = [this](const QString &id, quint64 operation, AgentVaultResult result) {
        emit loadFinished(id, operation, std::move(result));
    };
    if (!lowerHex(serverId, 64) || !isAvailable()) {
        post(this, emitResult, serverId, operationId,
             {isAvailable() ? AgentVaultStatus::BackendError : AgentVaultStatus::Unavailable,
              {},
              QStringLiteral("安全的 Agent 设备身份存储不可用。")});
        return;
    }
    passwords::submit(this, passwords::Operation::Read, Service, serverId, {},
                      [this, serverId, operationId](passwords::Result reply) {
        const auto status = mapStatus(reply.status);
        AgentVaultResult result{status, {}, status == AgentVaultStatus::Ok ? QString{}
            : QStringLiteral("系统凭据库操作失败。")};
        if (result.ok())
            result = decode(serverId, std::move(reply.data));
        emit loadFinished(serverId, operationId, std::move(result));
    });
}

void AgentIdentityVault::save(AgentEnrollmentSecret enrollment, const quint64 operationId) {
    const QString serverId = enrollment.serverId;
    const auto emitResult = [this](const QString &id, quint64 operation, AgentVaultResult result) {
        emit saveFinished(id, operation, std::move(result));
    };
    if (!valid(enrollment) || !isAvailable()) {
        clear(enrollment.identityPrivateKey);
        clear(enrollment.deviceToken);
        post(this, emitResult, serverId, operationId,
             {isAvailable() ? AgentVaultStatus::BackendError : AgentVaultStatus::Unavailable,
              {},
              QStringLiteral("无法安全保存 Agent 设备身份。")});
        return;
    }
    QByteArray payload = encode(enrollment);
    clear(enrollment.identityPrivateKey);
    clear(enrollment.deviceToken);
    passwords::submit(this, passwords::Operation::Write, Service, serverId, std::move(payload),
                      [this, serverId, operationId](passwords::Result reply) {
        const auto status = mapStatus(reply.status);
        AgentVaultResult result{status, {}, status == AgentVaultStatus::Ok ? QString{}
            : QStringLiteral("系统凭据库操作失败。")};
        emit saveFinished(serverId, operationId, std::move(result));
    });
}

void AgentIdentityVault::remove(const QString &serverId, const quint64 operationId) {
    const auto emitResult = [this](const QString &id, quint64 operation, AgentVaultResult result) {
        emit removeFinished(id, operation, std::move(result));
    };
    if (!lowerHex(serverId, 64) || !isAvailable()) {
        post(this, emitResult, serverId, operationId,
             {isAvailable() ? AgentVaultStatus::BackendError : AgentVaultStatus::Unavailable,
              {},
              QStringLiteral("无法安全移除 Agent 设备身份。")});
        return;
    }
    passwords::submit(this, passwords::Operation::Remove, Service, serverId, {},
                      [this, serverId, operationId](passwords::Result reply) {
        const auto status = mapStatus(reply.status);
        AgentVaultResult result{status, {}, status == AgentVaultStatus::Ok ? QString{}
            : QStringLiteral("系统凭据库操作失败。")};
        emit removeFinished(serverId, operationId, std::move(result));
    });
}

} // namespace remote::agent
