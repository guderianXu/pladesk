#include "agent/AgentApiClient.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QStringView>

#include <algorithm>
#include <memory>

namespace remote::agent {
namespace {

constexpr qsizetype MaximumResponseBytes = 1024 * 1024;

struct PendingResponse {
    QByteArray bytes;
    bool tooLarge = false;
};

bool isLoopbackHost(const QString &host) {
    if (host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    QHostAddress address;
    return address.setAddress(host) && address.isLoopback();
}

QByteArray authorizationHeader(QByteArray scheme, const QByteArray &token) {
    if (token.isEmpty() || token.contains(' ') || token.contains('\r') || token.contains('\n'))
        return {};
    scheme += ' ';
    scheme += token;
    return scheme;
}

} // namespace

AgentApiClient::AgentApiClient(QObject *parent) : QObject(parent) {
    qRegisterMetaType<AgentApiResult>();
}

QUrl AgentApiClient::endpoint() const noexcept {
    return m_endpoint;
}

bool AgentApiClient::setEndpoint(const QUrl &endpoint, QString *error) {
    const QString scheme = endpoint.scheme().toLower();
    const bool permittedScheme =
        scheme == QStringLiteral("https") ||
        (scheme == QStringLiteral("http") && isLoopbackHost(endpoint.host()));
    if (!endpoint.isValid() || endpoint.host().isEmpty() || !permittedScheme ||
        !endpoint.userInfo().isEmpty() || endpoint.hasQuery() || endpoint.hasFragment() ||
        (!endpoint.path().isEmpty() && endpoint.path() != QStringLiteral("/"))) {
        if (error)
            *error = QStringLiteral(
                "Agent 服务器必须是 HTTPS 源地址，且不能包含凭据、查询参数或路径。");
        return false;
    }
    m_endpoint = endpoint;
    m_endpoint.setPath({});
    m_endpoint.setQuery(QString{});
    m_endpoint.setFragment(QString{});
    return true;
}

bool AgentApiClient::setTrustedCaCertificate(const QByteArray &pem, QString *error) {
    const auto certificates = QSslCertificate::fromData(pem, QSsl::Pem);
    if (certificates.isEmpty()) {
        if (error)
            *error = QStringLiteral("Agent 服务器 CA 证书无效。");
        return false;
    }
    m_additionalCaCertificates = certificates;
    return true;
}

quint64 AgentApiClient::probeServer(QString expectedServerId) {
    return send("GET", QStringLiteral("/v1/server/info"), {}, {}, QStringLiteral("server-info"),
                std::move(expectedServerId));
}

quint64 AgentApiClient::setupStatus(QString expectedServerId) {
    return send("GET", QStringLiteral("/v1/setup/status"), {}, {},
                QStringLiteral("setup-status"), std::move(expectedServerId));
}

quint64 AgentApiClient::initializeOwner(QString username, QString password, QString setupCode) {
    QJsonObject body{{QStringLiteral("username"), std::move(username)},
                     {QStringLiteral("password"), password},
                     {QStringLiteral("setupCode"), setupCode}};
    password.fill(QChar{});
    setupCode.fill(QChar{});
    return send("POST", QStringLiteral("/v1/setup/owner"), {}, std::move(body),
                QStringLiteral("setup-owner"));
}

quint64 AgentApiClient::login(QString username, QString password) {
    QJsonObject body{{QStringLiteral("username"), std::move(username)},
                     {QStringLiteral("password"), password}};
    password.fill(QChar{});
    return send("POST", QStringLiteral("/v1/auth/login"), {}, std::move(body),
                QStringLiteral("login"));
}

quint64 AgentApiClient::logout(const QByteArray &ownerToken) {
    return send("POST", QStringLiteral("/v1/auth/logout"),
                authorizationHeader("Bearer", ownerToken), {}, QStringLiteral("logout"));
}

quint64 AgentApiClient::devices(const QByteArray &ownerToken) {
    return send("GET", QStringLiteral("/v1/devices"), authorizationHeader("Bearer", ownerToken),
                {}, QStringLiteral("devices"));
}

quint64 AgentApiClient::enroll(const QByteArray &ownerToken, const QJsonObject &device) {
    return send("POST", QStringLiteral("/v1/devices"), authorizationHeader("Bearer", ownerToken),
                device, QStringLiteral("enroll"));
}

quint64 AgentApiClient::renameDevice(const QByteArray &ownerToken, QString deviceId,
                                     QString displayName) {
    if (!validDeviceId(deviceId) || !validDisplayName(displayName))
        return send({}, {}, {}, {}, QStringLiteral("invalid-device"));
    return send("PATCH", QStringLiteral("/v1/devices/") + deviceId,
                authorizationHeader("Bearer", ownerToken),
                {{QStringLiteral("displayName"), std::move(displayName)}},
                QStringLiteral("rename-device"));
}

quint64 AgentApiClient::revokeDevice(const QByteArray &ownerToken, QString deviceId) {
    if (!validDeviceId(deviceId))
        return send({}, {}, {}, {}, QStringLiteral("invalid-device"));
    return send("DELETE", QStringLiteral("/v1/devices/") + deviceId,
                authorizationHeader("Bearer", ownerToken), {}, QStringLiteral("revoke-device"));
}

quint64 AgentApiClient::heartbeat(const QByteArray &deviceToken, const QJsonObject &capabilities) {
    return send("POST", QStringLiteral("/v1/device/heartbeat"),
                authorizationHeader("Device", deviceToken), capabilities,
                QStringLiteral("heartbeat"));
}

quint64 AgentApiClient::iceConfig(const QByteArray &deviceToken) {
    return send("GET", QStringLiteral("/v1/agent/ice-config"),
                authorizationHeader("Device", deviceToken), {}, QStringLiteral("ice-config"));
}

quint64 AgentApiClient::incomingSessions(const QByteArray &deviceToken) {
    return send("GET", QStringLiteral("/v1/device/sessions"),
                authorizationHeader("Device", deviceToken), {},
                QStringLiteral("incoming-sessions"));
}

quint64 AgentApiClient::createSession(const QByteArray &deviceToken, const QJsonObject &offer) {
    return send("POST", QStringLiteral("/v1/agent/sessions"),
                authorizationHeader("Device", deviceToken), offer,
                QStringLiteral("create-session"));
}

quint64 AgentApiClient::session(const QByteArray &deviceToken, QString sessionId) {
    if (!validSessionId(sessionId))
        return send({}, {}, {}, {}, QStringLiteral("invalid-session"));
    return send("GET", QStringLiteral("/v1/agent/sessions/") + sessionId,
                authorizationHeader("Device", deviceToken), {}, QStringLiteral("session"));
}

quint64 AgentApiClient::answerSession(const QByteArray &deviceToken, QString sessionId,
                                      const QJsonObject &answer) {
    if (!validSessionId(sessionId))
        return send({}, {}, {}, {}, QStringLiteral("invalid-session"));
    return send("POST",
                QStringLiteral("/v1/agent/sessions/") + sessionId + QStringLiteral("/answer"),
                authorizationHeader("Device", deviceToken), answer, QStringLiteral("answer"));
}

quint64 AgentApiClient::addCandidates(const QByteArray &deviceToken, QString sessionId,
                                      const QJsonObject &candidates) {
    if (!validSessionId(sessionId))
        return send({}, {}, {}, {}, QStringLiteral("invalid-session"));
    return send(
        "POST", QStringLiteral("/v1/agent/sessions/") + sessionId + QStringLiteral("/candidates"),
        authorizationHeader("Device", deviceToken), candidates, QStringLiteral("candidates"));
}

quint64 AgentApiClient::cancelSession(const QByteArray &deviceToken, QString sessionId) {
    if (!validSessionId(sessionId))
        return send({}, {}, {}, {}, QStringLiteral("invalid-session"));
    return send("DELETE", QStringLiteral("/v1/agent/sessions/") + sessionId,
                authorizationHeader("Device", deviceToken), {}, QStringLiteral("cancel-session"));
}

quint64 AgentApiClient::send(QByteArray method, QString path, QByteArray authorization,
                             QJsonObject body, QString operation, QString expectedServerId) {
    const quint64 requestId = m_nextRequestId++;
    if (m_endpoint.isEmpty() || method.isEmpty() || path.isEmpty() ||
        (authorization.isEmpty() && operation != QStringLiteral("login") &&
         operation != QStringLiteral("server-info") &&
         operation != QStringLiteral("setup-status") &&
         operation != QStringLiteral("setup-owner"))) {
        QMetaObject::invokeMethod(
            this,
            [this, requestId, operation = std::move(operation)] {
                emit requestFinished(requestId, operation,
                                     {0, {}, QStringLiteral("Agent API 请求无效。")});
            },
            Qt::QueuedConnection);
        return requestId;
    }

    QUrl url = m_endpoint;
    url.setPath(path);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15'000);
    if (!authorization.isEmpty())
        request.setRawHeader("Authorization", authorization);
    if (!m_additionalCaCertificates.isEmpty()) {
        auto ssl = request.sslConfiguration();
        auto authorities = ssl.caCertificates();
        authorities.append(m_additionalCaCertificates);
        ssl.setCaCertificates(authorities);
        request.setSslConfiguration(ssl);
    }

    QByteArray payload;
    if (!body.isEmpty())
        payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
    if (operation == QStringLiteral("login") || operation == QStringLiteral("setup-owner")) {
        if (body.contains(QStringLiteral("password")))
            body.insert(QStringLiteral("password"), QString{});
        if (body.contains(QStringLiteral("setupCode")))
            body.insert(QStringLiteral("setupCode"), QString{});
    }
    QNetworkReply *reply = nullptr;
    if (method == "GET")
        reply = m_network.get(request);
    else if (method == "POST")
        reply = m_network.post(request, payload);
    else if (method == "DELETE")
        reply = m_network.deleteResource(request);
    else
        reply = m_network.sendCustomRequest(request, method, payload);
    payload.fill('\0');

    const auto pending = std::make_shared<PendingResponse>();
    reply->setReadBufferSize(MaximumResponseBytes + 1);
    const auto drain = [reply, pending] {
        pending->bytes += reply->readAll();
        if (pending->bytes.size() > MaximumResponseBytes) {
            pending->tooLarge = true;
            pending->bytes.fill('\0');
            pending->bytes.clear();
            reply->abort();
        }
    };
    connect(reply, &QIODevice::readyRead, this, drain);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, pending, drain, requestId, operation = std::move(operation),
             expectedServerId = std::move(expectedServerId)]() mutable {
                drain();
                AgentApiResult result;
                result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (pending->tooLarge) {
                    result.error = QStringLiteral("Agent 服务器响应超过 1 MiB 限制。");
                } else if (!pending->bytes.isEmpty()) {
                    QJsonParseError parseError;
                    const auto document = QJsonDocument::fromJson(pending->bytes, &parseError);
                    if (parseError.error != QJsonParseError::NoError || !document.isObject())
                        result.error = QStringLiteral("Agent 服务器返回了无效的 JSON。");
                    else
                        result.body = document.object();
                }
                if (reply->error() != QNetworkReply::NoError && result.error.isEmpty()) {
                    const QString serverMessage = result.body.value(QStringLiteral("message")).toString();
                    result.error = serverMessage.isEmpty() ? reply->errorString() : serverMessage;
                }
                if ((operation == QStringLiteral("server-info") ||
                     operation == QStringLiteral("setup-status")) && result.ok() &&
                    !expectedServerId.isEmpty() &&
                    result.body.value(QStringLiteral("serverId")).toString() != expectedServerId) {
                    result.status = 495;
                    result.error = QStringLiteral("服务器身份与先前信任的服务器不一致。");
                }
                pending->bytes.fill('\0');
                emit requestFinished(requestId, operation, std::move(result));
                reply->deleteLater();
            });
    return requestId;
}

bool AgentApiClient::validSessionId(const QStringView id) noexcept {
    if (id.size() != 32)
        return false;
    for (const QChar character : id) {
        if (!character.isDigit() &&
            !(character >= QLatin1Char('a') && character <= QLatin1Char('f')))
            return false;
    }
    return true;
}

bool AgentApiClient::validDeviceId(const QStringView id) noexcept {
    return id.size() == 32 && std::all_of(id.cbegin(), id.cend(), [](const QChar character) {
        return character.isDigit() ||
               (character >= QLatin1Char('a') && character <= QLatin1Char('f'));
    });
}

bool AgentApiClient::validDisplayName(const QStringView name) noexcept {
    if (name.isEmpty() || name.size() > 128 || name != name.trimmed())
        return false;
    return std::none_of(name.cbegin(), name.cend(), [](const QChar character) {
        return character.isNull() || character == QLatin1Char('\r') || character == QLatin1Char('\n');
    });
}

} // namespace remote::agent
