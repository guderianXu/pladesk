#include "remote/server/ApiService.h"

#include "remote/server/CredentialHasher.h"

#include <boost/json.hpp>
#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <stdexcept>

namespace remote::server {
namespace {

using JsonObject = boost::json::object;

std::string jsonString(const boost::json::value &value) {
    return boost::json::serialize(value);
}

ApiResponse errorResponse(const unsigned status, std::string_view code, std::string_view message) {
    JsonObject body;
    body["error"] = code;
    body["message"] = message;
    return ApiResponse{status, jsonString(body), true};
}

std::string loginKey(std::string_view remoteAddress) {
    return remoteAddress.empty() ? std::string("unknown") : std::string(remoteAddress);
}

std::optional<std::string> readSetupSecret(const std::filesystem::path &path) {
    std::error_code error;
    if (path.empty() || !std::filesystem::is_regular_file(path, error) || error)
        return std::nullopt;
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return std::nullopt;
    std::string value((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (value.size() > 256) {
        CredentialHasher::clear(value);
        return std::nullopt;
    }
    while (!value.empty() && (value.back() == '\n' || value.back() == '\r' ||
                              value.back() == ' ' || value.back() == '\t'))
        value.pop_back();
    const bool valid = value.size() == 64 &&
                       std::all_of(value.begin(), value.end(), [](const unsigned char character) {
                           return (character >= '0' && character <= '9') ||
                                  (character >= 'a' && character <= 'f') ||
                                  (character >= 'A' && character <= 'F');
                       });
    if (!valid) {
        CredentialHasher::clear(value);
        return std::nullopt;
    }
    return value;
}

std::optional<JsonObject> parseObject(std::string_view body) {
    boost::json::error_code error;
    auto parsed = boost::json::parse(body, error);
    if (error || !parsed.is_object())
        return std::nullopt;
    return std::move(parsed.as_object());
}

std::optional<std::string> requiredString(const JsonObject &object, std::string_view name,
                                          std::size_t maximum) {
    const auto *value = object.if_contains(name);
    if (!value || !value->is_string() || value->as_string().empty() ||
        value->as_string().size() > maximum)
        return std::nullopt;
    return std::string(value->as_string());
}

std::optional<std::uint64_t> unsignedInteger(const boost::json::value *value) {
    if (!value)
        return std::nullopt;
    if (value->is_uint64())
        return value->as_uint64();
    if (value->is_int64() && value->as_int64() >= 0)
        return static_cast<std::uint64_t>(value->as_int64());
    return std::nullopt;
}

std::string base64(std::span<const unsigned char> bytes) {
    std::string result(4 * ((bytes.size() + 2) / 3), '\0');
    const int size = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(result.data()), bytes.data(),
                                     static_cast<int>(bytes.size()));
    if (size <= 0)
        throw std::runtime_error("Unable to encode binary API field");
    result.resize(static_cast<std::size_t>(size));
    return result;
}

std::optional<std::vector<unsigned char>> decodeBase64(std::string_view value,
                                                       std::size_t expectedSize) {
    if (value.empty() || value.size() > 4096 || value.size() % 4 != 0)
        return std::nullopt;
    std::vector<unsigned char> decoded(3 * (value.size() / 4));
    const int size =
        EVP_DecodeBlock(decoded.data(), reinterpret_cast<const unsigned char *>(value.data()),
                        static_cast<int>(value.size()));
    if (size < 0)
        return std::nullopt;
    std::size_t actual = static_cast<std::size_t>(size);
    if (value.ends_with("=="))
        actual -= 2;
    else if (value.ends_with('='))
        --actual;
    decoded.resize(actual);
    return actual == expectedSize ? std::optional(std::move(decoded)) : std::nullopt;
}

std::optional<DeviceCapabilities> capabilities(const JsonObject &object) {
    DeviceCapabilities result;
    const auto boolean = [&object](std::string_view name, bool &target) {
        const auto *value = object.if_contains(name);
        if (!value)
            return true;
        if (!value->is_bool())
            return false;
        target = value->as_bool();
        return true;
    };
    if (!boolean("screenCapture", result.screenCapture) ||
        !boolean("audioPlayback", result.audioPlayback) ||
        !boolean("audioCapture", result.audioCapture) || !boolean("clipboard", result.clipboard) ||
        !boolean("fileTransfer", result.fileTransfer) ||
        !boolean("nativeGamepad", result.nativeGamepad))
        return std::nullopt;
    if (const auto *monitors = object.if_contains("monitorCount")) {
        const auto count = unsignedInteger(monitors);
        if (!count || *count > 32)
            return std::nullopt;
        result.monitorCount = static_cast<std::uint32_t>(*count);
    }
    return result;
}

JsonObject capabilitiesJson(const DeviceCapabilities &value) {
    JsonObject result;
    result["screenCapture"] = value.screenCapture;
    result["audioPlayback"] = value.audioPlayback;
    result["audioCapture"] = value.audioCapture;
    result["clipboard"] = value.clipboard;
    result["fileTransfer"] = value.fileTransfer;
    result["nativeGamepad"] = value.nativeGamepad;
    result["monitorCount"] = value.monitorCount;
    return result;
}

JsonObject deviceJson(const DeviceRecord &device) {
    JsonObject result;
    result["id"] = device.id;
    result["displayName"] = device.displayName;
    result["platform"] = device.platform;
    result["protocolVersion"] = device.protocolVersion;
    result["publicKey"] = base64(device.publicKey);
    result["capabilities"] = capabilitiesJson(device.capabilities);
    result["online"] = device.online;
    result["busy"] = device.busy;
    result["lastSeenAt"] = device.lastSeenAt;
    return result;
}

std::optional<std::vector<AgentCandidateDescription>> candidates(const JsonObject &object) {
    std::vector<AgentCandidateDescription> result;
    const auto *value = object.if_contains("candidates");
    if (!value)
        return result;
    if (!value->is_array() || value->as_array().size() > 32)
        return std::nullopt;
    for (const auto &candidate : value->as_array()) {
        if (!candidate.is_object())
            return std::nullopt;
        const auto &fields = candidate.as_object();
        const auto value = requiredString(fields, "candidate", 1024);
        const auto mid = requiredString(fields, "mid", 64);
        if (!value || !mid)
            return std::nullopt;
        AgentCandidateDescription description(*value, *mid);
        if (!DeviceStore::validCandidate(description))
            return std::nullopt;
        result.push_back(std::move(description));
    }
    return result;
}

std::optional<JsonObject> sessionJson(const AgentSession &session) {
    if (session.controllerPublicKey.size() != 32 || session.controlledPublicKey.size() != 32)
        return std::nullopt;
    JsonObject result;
    result["id"] = session.id;
    result["controllerDeviceId"] = session.controllerDeviceId;
    result["controlledDeviceId"] = session.controlledDeviceId;
    result["controllerPublicKey"] = base64(session.controllerPublicKey);
    result["controlledPublicKey"] = base64(session.controlledPublicKey);
    result["state"] = agentSessionStateName(session.state);
    result["offerEphemeralKey"] = base64(session.offerEphemeralKey);
    result["offerNonce"] = base64(session.offerNonce);
    result["offerSignature"] = base64(session.offerSignature);
    result["offerTransportType"] = session.offerTransportType;
    result["offerTransportDescription"] = session.offerTransportDescription;
    if (!session.answerEphemeralKey.empty())
        result["answerEphemeralKey"] = base64(session.answerEphemeralKey);
    if (!session.answerSignature.empty())
        result["answerSignature"] = base64(session.answerSignature);
    if (!session.answerTransportType.empty())
        result["answerTransportType"] = session.answerTransportType;
    if (!session.answerTransportDescription.empty())
        result["answerTransportDescription"] = session.answerTransportDescription;
    boost::json::array candidateArray;
    for (const auto &candidate : session.candidates) {
        JsonObject item;
        item["sequence"] = candidate.sequence;
        item["senderDeviceId"] = candidate.senderDeviceId;
        item["candidate"] = candidate.value;
        item["mid"] = candidate.mid;
        candidateArray.emplace_back(std::move(item));
    }
    result["candidates"] = std::move(candidateArray);
    result["expiresAt"] = session.expiresAt;
    return result;
}

std::optional<std::string> routeId(std::string_view target, std::string_view prefix,
                                   std::string_view suffix = {}) {
    if (!target.starts_with(prefix) || !target.ends_with(suffix) ||
        target.size() <= prefix.size() + suffix.size())
        return std::nullopt;
    const auto id = target.substr(prefix.size(), target.size() - prefix.size() - suffix.size());
    if (id.find('/') != std::string_view::npos || id.size() != 32 ||
        !std::all_of(id.begin(), id.end(), [](const unsigned char character) {
            return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
        }))
        return std::nullopt;
    return std::string(id);
}

} // namespace

ApiService::ApiService(AccountStore &accounts, DeviceStore &devices, ServerIdentity identity,
                       TurnCredentialService *turn, std::filesystem::path setupSecretFile)
    : m_accounts(accounts)
    , m_devices(devices)
    , m_identity(std::move(identity))
    , m_turn(turn)
    , m_setupSecretFile(std::move(setupSecretFile)) {}

ApiResponse ApiService::handle(ApiRequest request) {
    if (request.method == "GET" && request.target == "/healthz")
        return json(200, R"({"status":"ok"})");

    if (request.method == "GET" && request.target == "/v1/server/info") {
        JsonObject body;
        body["serverId"] = m_identity.id();
        body["protocolVersion"] = 1;
        body["product"] = "PlaDesk Self-Hosted";
        body["deviceOnlineLeaseSeconds"] = DeviceStore::OnlineLeaseSeconds;
        body["sessionOfferLifetimeSeconds"] = DeviceStore::SessionLifetimeSeconds;
        return json(200, jsonString(body));
    }

    if (request.method == "GET" && request.target == "/v1/setup/status") {
        JsonObject body;
        const bool initialized = m_accounts.ownerExists();
        body["initialized"] = initialized;
        body["setupRequired"] = !initialized;
        body["serverId"] = m_identity.id();
        body["passwordMinimumLength"] = 11;
        return json(200, jsonString(body));
    }

    if (request.method == "POST" && request.target == "/v1/setup/owner") {
        boost::json::error_code parseError;
        boost::json::value parsed = boost::json::parse(request.body, parseError);
        std::fill(request.body.begin(), request.body.end(), '\0');
        request.body.clear();
        if (parseError || !parsed.is_object())
            return errorResponse(400, "invalid_json", "The request body must be a JSON object.");

        auto &object = parsed.as_object();
        const auto usernameValue = requiredString(object, "username", 64);
        auto *passwordValue = object.if_contains("password");
        auto *setupCodeValue = object.if_contains("setupCode");
        if (!usernameValue || !passwordValue || !passwordValue->is_string() ||
            !setupCodeValue || !setupCodeValue->is_string() ||
            passwordValue->as_string().empty() || passwordValue->as_string().size() > 1'024 ||
            setupCodeValue->as_string().empty() || setupCodeValue->as_string().size() > 128) {
            if (passwordValue && passwordValue->is_string())
                std::fill(passwordValue->as_string().begin(), passwordValue->as_string().end(), '\0');
            if (setupCodeValue && setupCodeValue->is_string())
                std::fill(setupCodeValue->as_string().begin(), setupCodeValue->as_string().end(), '\0');
            return errorResponse(400, "invalid_setup", "Username, password, and setup code are required.");
        }

        std::string password(passwordValue->as_string());
        std::string setupCode(setupCodeValue->as_string());
        std::fill(passwordValue->as_string().begin(), passwordValue->as_string().end(), '\0');
        std::fill(setupCodeValue->as_string().begin(), setupCodeValue->as_string().end(), '\0');
        const auto clearSecrets = [&] {
            CredentialHasher::clear(password);
            CredentialHasher::clear(setupCode);
        };
        const std::string key = "setup:" + loginKey(request.remoteAddress);
        const auto now = std::chrono::steady_clock::now();
        if (loginBlocked(key, now)) {
            clearSecrets();
            return errorResponse(429, "temporarily_locked",
                                 "Too many setup attempts. Try again later.");
        }

        std::lock_guard setupLock(m_setupMutex);
        if (m_accounts.ownerExists()) {
            clearSecrets();
            return errorResponse(409, "already_initialized",
                                 "The PlaDesk owner account is already initialized.");
        }
        auto expected = readSetupSecret(m_setupSecretFile);
        if (!expected) {
            clearSecrets();
            return errorResponse(503, "setup_unavailable",
                                 "Server setup is not available. Generate a new setup code locally.");
        }
        const bool setupCodeMatches = setupCode.size() == expected->size() &&
                                      CRYPTO_memcmp(setupCode.data(), expected->data(),
                                                    expected->size()) == 0;
        CredentialHasher::clear(*expected);
        if (!setupCodeMatches) {
            recordLoginFailure(key, now);
            clearSecrets();
            return errorResponse(401, "setup_rejected", "The setup code is invalid.");
        }

        std::optional<AccountIdentity> account;
        try {
            m_accounts.createOwner(*usernameValue, password);
            account = m_accounts.authenticate(*usernameValue, password);
        } catch (const std::invalid_argument &exception) {
            clearSecrets();
            return errorResponse(400, "invalid_owner", exception.what());
        } catch (...) {
            clearSecrets();
            throw;
        }
        clearSecrets();
        if (!account)
            throw std::runtime_error("Created owner account could not be authenticated");
        std::error_code removeError;
        std::filesystem::remove(m_setupSecretFile, removeError);
        clearLoginFailures(key);
        JsonObject body;
        body["accessToken"] = m_accounts.createSession(*account, std::chrono::hours(24));
        body["tokenType"] = "Bearer";
        body["expiresIn"] = 86'400;
        body["username"] = account->username;
        body["serverId"] = m_identity.id();
        return json(201, jsonString(body));
    }

    if (request.method == "POST" && request.target == "/v1/auth/login") {
        boost::json::error_code parseError;
        boost::json::value parsed = boost::json::parse(request.body, parseError);
        std::fill(request.body.begin(), request.body.end(), '\0');
        request.body.clear();
        if (parseError || !parsed.is_object())
            return errorResponse(400, "invalid_json", "The request body must be a JSON object.");

        auto &object = parsed.as_object();
        const auto *usernameValue = object.if_contains("username");
        auto *passwordValue = object.if_contains("password");
        if (!usernameValue || !usernameValue->is_string() || !passwordValue ||
            !passwordValue->is_string()) {
            if (passwordValue && passwordValue->is_string()) {
                auto &password = passwordValue->as_string();
                std::fill(password.begin(), password.end(), '\0');
            }
            return errorResponse(400, "invalid_credentials",
                                 "Both username and password are required.");
        }

        const std::string username(usernameValue->as_string());
        std::string password(passwordValue->as_string());
        std::fill(passwordValue->as_string().begin(), passwordValue->as_string().end(), '\0');
        const std::string key = loginKey(request.remoteAddress);
        const auto now = std::chrono::steady_clock::now();
        if (loginBlocked(key, now)) {
            CredentialHasher::clear(password);
            return errorResponse(429, "temporarily_locked",
                                 "Too many login attempts. Try again later.");
        }

        std::optional<AccountIdentity> account;
        try {
            account = m_accounts.authenticate(username, password);
        } catch (...) {
            CredentialHasher::clear(password);
            throw;
        }
        CredentialHasher::clear(password);
        if (!account) {
            recordLoginFailure(key, now);
            return errorResponse(401, "authentication_failed", "Invalid username or password.");
        }

        clearLoginFailures(key);
        const std::string token = m_accounts.createSession(*account, std::chrono::hours(24));
        JsonObject body;
        body["accessToken"] = token;
        body["tokenType"] = "Bearer";
        body["expiresIn"] = 86'400;
        body["username"] = account->username;
        body["serverId"] = m_identity.id();
        return json(200, jsonString(body));
    }

    const std::string ownerCredential = bearerToken(request.authorization);
    const auto owner =
        ownerCredential.empty() ? std::nullopt : m_accounts.validateSession(ownerCredential);

    if (request.method == "POST" && request.target == "/v1/auth/logout") {
        if (!owner)
            return errorResponse(401, "unauthorized", "A valid login session is required.");
        m_accounts.revokeSession(ownerCredential);
        return ApiResponse{204, {}, true};
    }

    if (request.target == "/v1/devices" && request.method == "POST") {
        if (!owner)
            return errorResponse(401, "unauthorized", "A valid owner session is required.");
        const auto body = parseObject(request.body);
        if (!body)
            return errorResponse(400, "invalid_json", "Invalid device enrollment body.");
        const auto displayName = requiredString(*body, "displayName", 128);
        const auto platform = requiredString(*body, "platform", 32);
        const auto keyText = requiredString(*body, "publicKey", 128);
        const auto version = unsignedInteger(body->if_contains("protocolVersion"));
        const auto *capsObject = body->if_contains("capabilities");
        const auto publicKey = keyText ? decodeBase64(*keyText, 32) : std::nullopt;
        const auto caps = capsObject && capsObject->is_object()
                              ? capabilities(capsObject->as_object())
                              : std::nullopt;
        if (!displayName || !platform || !version || *version != 1 || !publicKey || !caps ||
            !DeviceStore::validDisplayName(*displayName) || !DeviceStore::validPlatform(*platform))
            return errorResponse(400, "invalid_device", "Invalid device identity or capabilities.");
        const auto enrolled =
            m_devices.enroll(owner->id, *displayName, *platform, 1, *publicKey, *caps);
        if (!enrolled)
            return errorResponse(409, "device_exists",
                                 "This device public key is already enrolled.");
        JsonObject response = deviceJson(enrolled->device);
        response["deviceToken"] = enrolled->credential;
        return json(201, jsonString(response));
    }

    if (request.target == "/v1/devices" && request.method == "GET") {
        if (!owner)
            return errorResponse(401, "unauthorized", "A valid owner session is required.");
        boost::json::array items;
        for (const auto &device : m_devices.list(owner->id))
            items.emplace_back(deviceJson(device));
        JsonObject response;
        response["devices"] = std::move(items);
        return json(200, jsonString(response));
    }

    if (const auto id = routeId(request.target, "/v1/devices/"); id && request.method == "PATCH") {
        if (!owner)
            return errorResponse(401, "unauthorized", "A valid owner session is required.");
        const auto body = parseObject(request.body);
        const auto name = body ? requiredString(*body, "displayName", 128) : std::nullopt;
        if (!name || !m_devices.rename(owner->id, *id, *name))
            return errorResponse(404, "device_not_found", "Device not found or name is invalid.");
        return ApiResponse{204, {}, true};
    }

    if (const auto id = routeId(request.target, "/v1/devices/"); id && request.method == "DELETE") {
        if (!owner)
            return errorResponse(401, "unauthorized", "A valid owner session is required.");
        if (!m_devices.revoke(owner->id, *id))
            return errorResponse(404, "device_not_found", "Device not found.");
        return ApiResponse{204, {}, true};
    }

    const std::string agentCredential = deviceToken(request.authorization);
    const auto device =
        agentCredential.empty() ? std::nullopt : m_devices.authenticate(agentCredential);
    if (request.target == "/v1/device/heartbeat" && request.method == "POST") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        const auto body = parseObject(request.body);
        const auto caps = body ? capabilities(*body) : std::nullopt;
        if (!caps || !m_devices.heartbeat(device->id, *caps))
            return errorResponse(400, "invalid_heartbeat", "Invalid heartbeat capabilities.");
        return ApiResponse{204, {}, true};
    }

    if (request.target == "/v1/agent/ice-config" && request.method == "GET") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        if (!m_turn || !m_turn->available())
            return errorResponse(503, "turn_unavailable", "TURN relay is not configured.");
        const auto credentials = m_turn->issue(*device);
        boost::json::array urls;
        for (const auto &url : credentials.urls)
            urls.emplace_back(url);
        JsonObject server;
        server["urls"] = std::move(urls);
        server["username"] = credentials.username;
        server["credential"] = credentials.credential;
        boost::json::array servers;
        servers.emplace_back(std::move(server));
        JsonObject response;
        response["iceServers"] = std::move(servers);
        response["expiresAt"] = credentials.expiresAt;
        response["ttlSeconds"] = credentials.ttlSeconds;
        return json(200, jsonString(response));
    }

    if (request.target == "/v1/device/sessions" && request.method == "GET") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        boost::json::array items;
        for (const auto &session : m_devices.incomingSessions(*device)) {
            if (const auto encoded = sessionJson(session))
                items.emplace_back(*encoded);
        }
        JsonObject response;
        response["sessions"] = std::move(items);
        return json(200, jsonString(response));
    }

    if (request.target == "/v1/agent/sessions" && request.method == "POST") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        const auto body = parseObject(request.body);
        const auto target = body ? requiredString(*body, "controlledDeviceId", 32) : std::nullopt;
        const auto ephemeralText =
            body ? requiredString(*body, "ephemeralPublicKey", 128) : std::nullopt;
        const auto nonceText = body ? requiredString(*body, "nonce", 128) : std::nullopt;
        const auto signatureText = body ? requiredString(*body, "signature", 128) : std::nullopt;
        const auto transportType =
            body ? requiredString(*body, "transportType", 16) : std::nullopt;
        const auto transportDescription =
            body ? requiredString(*body, "transportDescription", 64 * 1024) : std::nullopt;
        const auto ephemeral = ephemeralText ? decodeBase64(*ephemeralText, 32) : std::nullopt;
        const auto nonce = nonceText ? decodeBase64(*nonceText, 32) : std::nullopt;
        const auto signature = signatureText ? decodeBase64(*signatureText, 64) : std::nullopt;
        const auto offeredCandidates = body ? candidates(*body) : std::nullopt;
        if (!target || !ephemeral || !nonce || !signature || !transportType ||
            !transportDescription || !offeredCandidates)
            return errorResponse(400, "invalid_offer", "Invalid session offer.");
        const auto created = m_devices.createSession(
            *device, *target, *ephemeral, *nonce, *signature, *transportType,
            *transportDescription, *offeredCandidates);
        if (!created)
            return errorResponse(404, "target_unavailable", "Controlled device is unavailable.");
        const auto encoded = sessionJson(*created);
        if (!encoded)
            return errorResponse(500, "session_unavailable", "Session identity data is invalid.");
        return json(201, jsonString(*encoded));
    }

    if (const auto id = routeId(request.target, "/v1/agent/sessions/");
        id && request.method == "GET") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        const auto found = m_devices.session(*device, *id);
        if (!found)
            return errorResponse(404, "session_not_found", "Session not found or expired.");
        const auto encoded = sessionJson(*found);
        return encoded ? json(200, jsonString(*encoded))
                       : errorResponse(404, "session_not_found", "Session not found or expired.");
    }

    if (const auto id = routeId(request.target, "/v1/agent/sessions/", "/answer");
        id && request.method == "POST") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        const auto body = parseObject(request.body);
        const auto *acceptedValue = body ? body->if_contains("accepted") : nullptr;
        if (!body || !acceptedValue || !acceptedValue->is_bool())
            return errorResponse(400, "invalid_answer", "Invalid session answer.");
        const bool accepted = acceptedValue->as_bool();
        const auto signatureText = requiredString(*body, "signature", 128);
        const auto signature = signatureText ? decodeBase64(*signatureText, 64) : std::nullopt;
        if (!signature)
            return errorResponse(400, "invalid_answer", "A signed session answer is required.");
        std::vector<unsigned char> ephemeral;
        std::string transportType;
        std::string transportDescription;
        if (accepted) {
            const auto encoded = requiredString(*body, "ephemeralPublicKey", 128);
            const auto decoded = encoded ? decodeBase64(*encoded, 32) : std::nullopt;
            if (!decoded)
                return errorResponse(400, "invalid_answer", "Accepted answers require a key.");
            ephemeral = *decoded;
            const auto type = requiredString(*body, "transportType", 16);
            const auto description = requiredString(*body, "transportDescription", 64 * 1024);
            if (!type || !description)
                return errorResponse(400, "invalid_answer",
                                     "Accepted answers require a transport description.");
            transportType = *type;
            transportDescription = *description;
        }
        const auto answerCandidates = candidates(*body);
        if (!answerCandidates || !m_devices.answerSession(*device, *id, accepted, ephemeral,
                                                          *signature, transportType,
                                                          transportDescription, *answerCandidates))
            return errorResponse(409, "answer_rejected", "Session cannot be answered.");
        return ApiResponse{204, {}, true};
    }

    if (const auto id = routeId(request.target, "/v1/agent/sessions/", "/candidates");
        id && request.method == "POST") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        const auto body = parseObject(request.body);
        const auto values = body ? candidates(*body) : std::nullopt;
        if (!values || !m_devices.addCandidates(*device, *id, *values))
            return errorResponse(409, "candidate_rejected", "Candidates cannot be added.");
        return ApiResponse{204, {}, true};
    }

    if (const auto id = routeId(request.target, "/v1/agent/sessions/");
        id && request.method == "DELETE") {
        if (!device)
            return errorResponse(401, "unauthorized_device",
                                 "A valid device credential is required.");
        if (!m_devices.cancelSession(*device, *id))
            return errorResponse(409, "cancel_rejected", "Session cannot be cancelled.");
        return ApiResponse{204, {}, true};
    }

    return errorResponse(404, "not_found", "The requested endpoint does not exist.");
}

bool ApiService::loginBlocked(const std::string_view key,
                              const std::chrono::steady_clock::time_point now) {
    std::lock_guard lock(m_attemptMutex);
    const auto found = m_loginAttempts.find(std::string(key));
    return found != m_loginAttempts.end() && now < found->second.blockedUntil;
}

void ApiService::recordLoginFailure(const std::string_view key,
                                    const std::chrono::steady_clock::time_point now) {
    std::lock_guard lock(m_attemptMutex);
    constexpr auto retention = std::chrono::minutes(10);
    for (auto item = m_loginAttempts.begin(); item != m_loginAttempts.end();) {
        const auto lastRelevant = std::max(item->second.windowStarted, item->second.blockedUntil);
        item = lastRelevant != std::chrono::steady_clock::time_point{} &&
                       now - lastRelevant >= retention
                   ? m_loginAttempts.erase(item)
                   : std::next(item);
    }
    constexpr std::size_t maximumTrackedAddresses = 4'096;
    if (!m_loginAttempts.contains(std::string(key)) &&
        m_loginAttempts.size() >= maximumTrackedAddresses) {
        const auto oldest =
            std::min_element(m_loginAttempts.begin(), m_loginAttempts.end(),
                             [](const auto &left, const auto &right) {
                                 return left.second.windowStarted < right.second.windowStarted;
                             });
        if (oldest != m_loginAttempts.end())
            m_loginAttempts.erase(oldest);
    }
    auto &attempt = m_loginAttempts[std::string(key)];
    constexpr auto window = std::chrono::minutes(1);
    if (attempt.windowStarted == std::chrono::steady_clock::time_point{} ||
        now - attempt.windowStarted >= window)
        attempt = LoginAttempt{0, now, {}};
    ++attempt.failures;
    if (attempt.failures >= 5)
        attempt.blockedUntil = now + window;
}

void ApiService::clearLoginFailures(const std::string_view key) {
    std::lock_guard lock(m_attemptMutex);
    m_loginAttempts.erase(std::string(key));
}

std::string ApiService::bearerToken(const std::string_view authorization) {
    constexpr std::string_view prefix = "Bearer ";
    if (!authorization.starts_with(prefix))
        return {};
    std::string token(authorization.substr(prefix.size()));
    return token.find_first_of(" \t\r\n") == std::string::npos ? token : std::string{};
}

std::string ApiService::deviceToken(const std::string_view authorization) {
    constexpr std::string_view prefix = "Device ";
    if (!authorization.starts_with(prefix))
        return {};
    std::string token(authorization.substr(prefix.size()));
    return token.find_first_of(" \t\r\n") == std::string::npos ? token : std::string{};
}

ApiResponse ApiService::json(const unsigned status, std::string body) {
    return ApiResponse{status, std::move(body), true};
}

} // namespace remote::server
