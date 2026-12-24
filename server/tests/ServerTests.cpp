#include "AgentCrypto.h"
#include "remote/server/AccountStore.h"
#include "remote/server/ApiService.h"
#include "remote/server/CredentialHasher.h"
#include "remote/server/DeviceStore.h"
#include "remote/server/ServerIdentity.h"

#include <boost/json.hpp>
#include <openssl/evp.h>
#include <sqlite3.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace {

constexpr std::string_view TestOfferSdp = "v=0\r\na=fingerprint:offer\r\n";
constexpr std::string_view TestAnswerSdp = "v=0\r\na=fingerprint:answer\r\n";

class TemporaryDirectory {
  public:
    TemporaryDirectory() {
        std::string pattern = "/tmp/remote-server-test-XXXXXX";
        char *created = ::mkdtemp(pattern.data());
        if (!created)
            throw std::runtime_error("Unable to create test directory");
        m_path = created;
    }

    ~TemporaryDirectory() {
        if (m_path.string().starts_with("/tmp/remote-server-test-"))
            std::filesystem::remove_all(m_path);
    }

    [[nodiscard]] const std::filesystem::path &path() const noexcept {
        return m_path;
    }

  private:
    std::filesystem::path m_path;
};

void require(const bool condition, const std::string_view message) {
    if (!condition)
        throw std::runtime_error(std::string(message));
}

std::string base64(const std::vector<unsigned char> &bytes) {
    std::string result(4 * ((bytes.size() + 2) / 3), '\0');
    const int size = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(result.data()), bytes.data(),
                                     static_cast<int>(bytes.size()));
    require(size > 0, "test base64 encoding failed");
    result.resize(static_cast<std::size_t>(size));
    return result;
}

void agentCryptoHandshake() {
    const auto controllerIdentity = remote::agent::generateEd25519KeyPair();
    const auto controlledIdentity = remote::agent::generateEd25519KeyPair();
    const auto controllerEphemeral = remote::agent::generateX25519KeyPair();
    const auto controlledEphemeral = remote::agent::generateX25519KeyPair();
    const std::string controllerId(32, '1');
    const std::string controlledId(32, '2');
    const std::string sessionId(32, '3');
    const std::vector<unsigned char> nonce(32, 0x5a);
    const auto offer = remote::agent::offerTranscript(controllerId, controlledId,
                                                      controllerEphemeral.publicKey, nonce,
                                                      "offer", TestOfferSdp);
    const auto signature = remote::agent::signEd25519(controllerIdentity.privateKey, offer);
    require(remote::agent::verifyEd25519(controllerIdentity.publicKey, offer, signature),
            "valid offer signature was rejected");
    auto tampered = offer;
    tampered.back() ^= 1;
    require(!remote::agent::verifyEd25519(controllerIdentity.publicKey, tampered, signature),
            "tampered offer signature was accepted");

    const auto answer = remote::agent::answerTranscript(sessionId, controllerId, controlledId,
                                                        controllerEphemeral.publicKey, nonce, true,
                                                        controlledEphemeral.publicKey, "offer",
                                                        TestOfferSdp, "answer", TestAnswerSdp);
    const auto answerSignature = remote::agent::signEd25519(controlledIdentity.privateKey, answer);
    require(remote::agent::verifyEd25519(controlledIdentity.publicKey, answer, answerSignature),
            "valid answer signature was rejected");
    const auto firstSecret = remote::agent::deriveX25519Secret(controllerEphemeral.privateKey,
                                                               controlledEphemeral.publicKey);
    const auto secondSecret = remote::agent::deriveX25519Secret(controlledEphemeral.privateKey,
                                                                controllerEphemeral.publicKey);
    require(firstSecret == secondSecret, "X25519 peers derived different secrets");
    require(remote::agent::deriveMediaKey(firstSecret, answer) ==
                remote::agent::deriveMediaKey(secondSecret, answer),
            "authenticated media keys did not match");
}

void turnCredentialIssuance() {
    remote::server::TurnCredentialService turn(
        "relay.example.test", 3478, "0123456789abcdef0123456789abcdef", [] { return 1'000; });
    remote::server::DeviceRecord device;
    device.id = std::string(32, 'a');
    const auto credentials = turn.issue(device);
    require(credentials.username == "1600:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            "TURN REST username did not contain its expiry and device id");
    require(credentials.credential == "LhzAj8ahIwNrRhzS3Trtla2/Sa4=",
            "TURN REST HMAC credential changed unexpectedly");
    require(credentials.urls.size() == 3 &&
                credentials.urls[1] == "turn:relay.example.test:3478?transport=udp" &&
                credentials.urls[2] == "turn:relay.example.test:3478?transport=tcp",
            "TURN ICE URLs are incomplete");
}

remote::server::CredentialHasher testHasher() {
    return remote::server::CredentialHasher(1'024, 8, 1);
}

void identityPersists() {
    TemporaryDirectory directory;
    const auto path = directory.path() / "identity.pem";
    const auto first = remote::server::ServerIdentity::loadOrCreate(path);
    const auto second = remote::server::ServerIdentity::loadOrCreate(path);
    require(first.id().size() == 64, "server identity must be a SHA-256 hex fingerprint");
    require(first.id() == second.id(),
            "server identity changed after reopening its data directory");
    require(first.publicKey() == second.publicKey(), "server public key changed after reopening");
}

void ownerAuthenticationAndReset() {
    TemporaryDirectory directory;
    const auto databasePath = directory.path() / "accounts.sqlite3";
    remote::server::AccountStore accounts(databasePath, testHasher());
    require(!accounts.ownerExists(), "fresh account database unexpectedly contains an owner");
    accounts.createOwner("owner", "correct horse battery staple");
    require(accounts.ownerExists(), "owner initialization was not persisted");
    require(accounts.authenticate("owner", "correct horse battery staple").has_value(),
            "valid credentials were rejected");
    require(!accounts.authenticate("owner", "incorrect password").has_value(),
            "invalid credentials were accepted");

    const auto identity = *accounts.authenticate("owner", "correct horse battery staple");
    const std::string token = accounts.createSession(identity, std::chrono::hours(1));
    require(accounts.validateSession(token).has_value(), "fresh session token was rejected");

    accounts.resetOwnerPassword("a completely different password");
    require(!accounts.validateSession(token).has_value(),
            "password reset did not revoke existing sessions");
    require(!accounts.authenticate("owner", "correct horse battery staple").has_value(),
            "old password remained valid after reset");
    require(accounts.authenticate("owner", "a completely different password").has_value(),
            "new password was not accepted after reset");

    std::ifstream database(databasePath, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(database)),
                            std::istreambuf_iterator<char>());
    require(bytes.find("correct horse battery staple") == std::string::npos,
            "plaintext password was found in the database");
    require(bytes.find("a completely different password") == std::string::npos,
            "reset plaintext password was found in the database");
}

void apiLoginLifecycle() {
    TemporaryDirectory directory;
    remote::server::AccountStore accounts(directory.path() / "accounts.sqlite3", testHasher());
    accounts.createOwner("owner", "correct horse battery staple");
    remote::server::DeviceStore devices(directory.path() / "accounts.sqlite3");
    auto identity = remote::server::ServerIdentity::loadOrCreate(directory.path() / "identity.pem");
    remote::server::ApiService api(accounts, devices, std::move(identity));

    auto info = api.handle({"GET", "/v1/server/info", {}, {}, "127.0.0.1"});
    require(info.status == 200, "server info endpoint failed");
    const auto parsedInfo = boost::json::parse(info.body).as_object();
    require(parsedInfo.at("protocolVersion").as_int64() == 1, "wrong protocol version");

    auto login = api.handle({"POST",
                             "/v1/auth/login",
                             R"({"username":"owner","password":"correct horse battery staple"})",
                             {},
                             "127.0.0.1"});
    require(login.status == 200, "valid API login failed");
    const auto loginBody = boost::json::parse(login.body).as_object();
    const std::string token(loginBody.at("accessToken").as_string());
    require(token.size() >= 32, "API returned an invalid access token");
    require(loginBody.at("serverId").as_string().size() == 64,
            "login response omitted the stable server identity");

    auto deviceList = api.handle({"GET", "/v1/devices", {}, "Bearer " + token, "127.0.0.1"});
    require(deviceList.status == 200, "authenticated device listing failed");
    auto logout = api.handle({"POST", "/v1/auth/logout", {}, "Bearer " + token, "127.0.0.1"});
    require(logout.status == 204, "logout failed");
    deviceList = api.handle({"GET", "/v1/devices", {}, "Bearer " + token, "127.0.0.1"});
    require(deviceList.status == 401, "logged-out token remained valid");
}

void apiFirstRunOwnerBinding() {
    TemporaryDirectory directory;
    const auto databasePath = directory.path() / "accounts.sqlite3";
    const auto setupPath = directory.path() / "owner-setup-code";
    const std::string setupCode(64, 'a');
    {
        std::ofstream setup(setupPath, std::ios::binary);
        setup << setupCode << '\n';
    }
    remote::server::AccountStore accounts(databasePath, testHasher());
    remote::server::DeviceStore devices(databasePath);
    auto identity = remote::server::ServerIdentity::loadOrCreate(directory.path() / "identity.pem");
    remote::server::ApiService api(accounts, devices, std::move(identity), nullptr, setupPath);

    const auto initial = api.handle({"GET", "/v1/setup/status", {}, {}, "127.0.0.1"});
    require(initial.status == 200, "setup status failed");
    const auto initialBody = boost::json::parse(initial.body).as_object();
    require(!initialBody.at("initialized").as_bool() &&
                initialBody.at("setupRequired").as_bool(),
            "fresh server did not report setup required");

    const auto rejected = api.handle(
        {"POST", "/v1/setup/owner",
         R"({"username":"owner","password":"correct horse battery staple","setupCode":")" +
             std::string(64, 'b') + "\"}",
         {}, "127.0.0.1"});
    require(rejected.status == 401 && !accounts.ownerExists(),
            "incorrect setup code created an owner");
    require(std::filesystem::is_regular_file(setupPath),
            "rejected setup attempt consumed the setup code");

    const auto weak = api.handle(
        {"POST", "/v1/setup/owner",
         R"({"username":"owner","password":"too-short","setupCode":")" + setupCode + "\"}",
         {}, "127.0.0.2"});
    require(weak.status == 400 && !accounts.ownerExists(),
            "weak first-run password was accepted");

    const auto created = api.handle(
        {"POST", "/v1/setup/owner",
         R"({"username":"owner","password":"12345678901","setupCode":")" +
             setupCode + "\"}",
         {}, "127.0.0.3"});
    require(created.status == 201 && accounts.ownerExists(), "first-run owner binding failed");
    const auto createdBody = boost::json::parse(created.body).as_object();
    require(createdBody.at("accessToken").as_string().size() >= 32,
            "first-run binding did not return a login session");
    require(!std::filesystem::exists(setupPath), "successful setup code remained reusable");

    const auto repeated = api.handle(
        {"POST", "/v1/setup/owner",
         R"({"username":"attacker","password":"another safe password","setupCode":")" +
             setupCode + "\"}",
         {}, "127.0.0.4"});
    require(repeated.status == 409, "initialized owner could be replaced through setup");
    const auto complete = api.handle({"GET", "/v1/setup/status", {}, {}, "127.0.0.1"});
    const auto completeBody = boost::json::parse(complete.body).as_object();
    require(completeBody.at("initialized").as_bool() &&
                !completeBody.at("setupRequired").as_bool(),
            "initialized server still reported setup required");
}

void apiRateLimitsInvalidPasswords() {
    TemporaryDirectory directory;
    remote::server::AccountStore accounts(directory.path() / "accounts.sqlite3", testHasher());
    accounts.createOwner("owner", "correct horse battery staple");
    remote::server::DeviceStore devices(directory.path() / "accounts.sqlite3");
    auto identity = remote::server::ServerIdentity::loadOrCreate(directory.path() / "identity.pem");
    remote::server::ApiService api(accounts, devices, std::move(identity));

    for (int attempt = 0; attempt < 5; ++attempt) {
        const auto response = api.handle({"POST",
                                          "/v1/auth/login",
                                          R"({"username":"owner","password":"wrong password"})",
                                          {},
                                          "203.0.113.1"});
        require(response.status == 401, "failed login was not rejected");
    }
    const auto blocked =
        api.handle({"POST",
                    "/v1/auth/login",
                    R"({"username":"owner","password":"correct horse battery staple"})",
                    {},
                    "203.0.113.1"});
    require(blocked.status == 429, "login throttle did not activate");

    const auto rotatedUsername =
        api.handle({"POST",
                    "/v1/auth/login",
                    R"({"username":"another-name","password":"correct horse battery staple"})",
                    {},
                    "203.0.113.1"});
    require(rotatedUsername.status == 429,
            "changing the username bypassed the source-address login throttle");
}

void devicePresenceAndSignaling() {
    TemporaryDirectory directory;
    const auto databasePath = directory.path() / "accounts.sqlite3";
    remote::server::AccountStore accounts(databasePath, testHasher());
    accounts.createOwner("owner", "correct horse battery staple");
    const auto owner = *accounts.authenticate("owner", "correct horse battery staple");
    std::int64_t fakeNow = 1'000;

    std::string firstCredential;
    std::string firstId;
    const auto firstIdentity = remote::agent::generateEd25519KeyPair();
    const auto secondIdentity = remote::agent::generateEd25519KeyPair();
    const auto outsiderIdentity = remote::agent::generateEd25519KeyPair();
    {
        remote::server::DeviceStore devices(databasePath, [&] { return fakeNow; });
        remote::server::DeviceCapabilities firstCaps;
        firstCaps.screenCapture = true;
        firstCaps.clipboard = true;
        firstCaps.monitorCount = 2;
        const auto first =
            devices.enroll(owner.id, "Workstation", "linux", 1, firstIdentity.publicKey, firstCaps);
        const auto second =
            devices.enroll(owner.id, "Laptop", "windows", 1, secondIdentity.publicKey, {});
        const auto outsider =
            devices.enroll(owner.id, "Phone", "android", 1, outsiderIdentity.publicKey, {});
        require(first && second && outsider, "device enrollment failed");
        require(
            !devices.enroll(owner.id, "Duplicate", "linux", 1, firstIdentity.publicKey, firstCaps),
            "duplicate public key was enrolled");
        firstCredential = first->credential;
        firstId = first->device.id;
        require(devices.authenticate(firstCredential).has_value(),
                "fresh device credential was rejected");
        require(devices.list(owner.id).size() == 3, "owner device list is incomplete");
        const auto deviceStatus = [&](const std::string_view id) {
            const auto listed = devices.list(owner.id);
            const auto found = std::find_if(
                listed.begin(), listed.end(),
                [&](const remote::server::DeviceRecord &device) { return device.id == id; });
            require(found != listed.end(), "device status lookup failed");
            return *found;
        };

        fakeNow += 46;
        require(!devices.list(owner.id).front().online, "expired heartbeat still appeared online");
        require(devices.heartbeat(first->device.id, firstCaps), "device heartbeat failed");
        require(devices.heartbeat(second->device.id, {}), "controlled heartbeat failed");
        require(devices.heartbeat(outsider->device.id, {}), "observer heartbeat failed");
        require(devices.authenticate(firstCredential)->online,
                "heartbeat did not renew the online lease");

        const auto offerKey = remote::agent::generateX25519KeyPair();
        const std::vector<unsigned char> offerNonce(32, 0x44);
        const auto offerSignature = remote::agent::signEd25519(
            firstIdentity.privateKey,
            remote::agent::offerTranscript(first->device.id, second->device.id, offerKey.publicKey,
                                           offerNonce, "offer", TestOfferSdp));
        require(!devices.createSession(first->device, second->device.id, offerKey.publicKey,
                                       offerNonce, offerSignature, "offer", TestOfferSdp, {}),
                "store offered a session to a device without screen capture");
        remote::server::DeviceCapabilities secondCaps;
        secondCaps.screenCapture = true;
        require(devices.heartbeat(second->device.id, secondCaps),
                "controlled screen-capture capability heartbeat failed");
        auto badOfferSignature = offerSignature;
        badOfferSignature.front() ^= 1;
        require(!devices.createSession(first->device, second->device.id, offerKey.publicKey,
                                       offerNonce, badOfferSignature, "offer", TestOfferSdp, {}),
                "store accepted a forged session offer");
        require(!devices.createSession(first->device, second->device.id, offerKey.publicKey,
                                       offerNonce, offerSignature, "offer",
                                       std::string(TestOfferSdp) + "a=tampered\r\n", {}),
                "store accepted an SDP offer that was changed after signing");
        auto spoofedController = first->device;
        spoofedController.publicKey.assign(32, 0xa1);
        const auto session =
            devices.createSession(spoofedController, second->device.id, offerKey.publicKey,
                                  offerNonce, offerSignature, "offer", TestOfferSdp,
                                  {{"candidate:controller", "0"}});
        require(session.has_value(), "session offer was not created");
        require(session->controllerPublicKey == firstIdentity.publicKey &&
                    session->controlledPublicKey == secondIdentity.publicKey,
                "created session did not include enrolled participant keys");
        require(!deviceStatus(first->device.id).busy && !deviceStatus(second->device.id).busy,
                "offered session incorrectly marked a device busy");
        const auto incoming = devices.incomingSessions(second->device);
        require(incoming.size() == 1, "controlled device did not receive its offer");
        require(incoming.front().controllerPublicKey == firstIdentity.publicKey &&
                    incoming.front().controlledPublicKey == secondIdentity.publicKey,
                "incoming session did not include enrolled participant keys");
        require(!devices.session(outsider->device, session->id),
                "non-participant read another device session");
        require(!devices.answerSession(first->device, session->id, true,
                                       std::vector<unsigned char>(32, 0x55),
                                       std::vector<unsigned char>(64, 0), "answer", TestAnswerSdp,
                                       {}),
                "controller answered its own offer");
        const auto answerKey = remote::agent::generateX25519KeyPair();
        const auto answerSignature = remote::agent::signEd25519(
            secondIdentity.privateKey,
            remote::agent::answerTranscript(session->id, first->device.id, second->device.id,
                                            offerKey.publicKey, offerNonce, true,
                                            answerKey.publicKey, "offer", TestOfferSdp, "answer",
                                            TestAnswerSdp));
        auto badAnswerSignature = answerSignature;
        badAnswerSignature.back() ^= 1;
        require(!devices.answerSession(second->device, session->id, true, answerKey.publicKey,
                                       badAnswerSignature, "answer", TestAnswerSdp, {}),
                "store accepted a forged session answer");
        require(!devices.answerSession(second->device, session->id, true, answerKey.publicKey,
                                       answerSignature, "answer",
                                       std::string(TestAnswerSdp) + "a=tampered\r\n", {}),
                "store accepted an SDP answer that was changed after signing");
        require(devices.answerSession(second->device, session->id, true, answerKey.publicKey,
                                      answerSignature, "answer", TestAnswerSdp,
                                      {{"candidate:controlled", "0"}}),
                "controlled device could not answer its offer");
        require(!devices.answerSession(second->device, session->id, true, answerKey.publicKey,
                                       answerSignature, "answer", TestAnswerSdp, {}),
                "session answer replay changed terminal state");
        require(devices.addCandidates(first->device, session->id,
                                      {{"candidate:later", "0"}}),
                "participant could not append a candidate");
        const auto accepted = devices.session(second->device, session->id);
        require(accepted && accepted->state == remote::server::AgentSessionState::Accepted,
                "accepted state was not persisted");
        require(accepted->controllerPublicKey == firstIdentity.publicKey &&
                    accepted->controlledPublicKey == secondIdentity.publicKey,
                "stored session did not retain enrolled participant keys");
        require(accepted->candidates.size() == 3, "candidate exchange was incomplete");
        require(deviceStatus(first->device.id).busy && deviceStatus(second->device.id).busy,
                "accepted session did not mark both participants busy");
        require(!deviceStatus(outsider->device.id).busy,
                "accepted session marked an unrelated device busy");

        fakeNow += remote::server::DeviceStore::OnlineLeaseSeconds + 1;
        const auto offlineController = deviceStatus(first->device.id);
        const auto offlineControlled = deviceStatus(second->device.id);
        require(!offlineController.online && !offlineController.busy && !offlineControlled.online &&
                    !offlineControlled.busy,
                "lease expiry did not clear the derived busy status");
        require(devices.heartbeat(first->device.id, firstCaps),
                "controller heartbeat did not restore the online lease");
        require(devices.heartbeat(second->device.id, secondCaps),
                "controlled heartbeat did not restore the online lease");
        remote::server::DeviceCapabilities outsiderCaps;
        outsiderCaps.screenCapture = true;
        require(devices.heartbeat(outsider->device.id, outsiderCaps),
                "observer heartbeat did not restore the online lease");
        require(deviceStatus(first->device.id).busy && deviceStatus(second->device.id).busy,
                "accepted session did not restore busy after heartbeat");
        require(devices.cancelSession(first->device, session->id),
                "controller could not cancel its accepted session");
        require(!deviceStatus(first->device.id).busy && !deviceStatus(second->device.id).busy,
                "cancelled session left a device busy");

        require(devices.revoke(owner.id, second->device.id), "device revocation failed");
        require(!devices.authenticate(second->credential),
                "revoked device credential remained valid");
        const auto cancelled = devices.session(first->device, session->id);
        require(cancelled && cancelled->state == remote::server::AgentSessionState::Cancelled,
                "revoking a participant did not cancel its session");

        const std::vector<unsigned char> expiringNonce(32, 0x45);
        const auto expiringSignature = remote::agent::signEd25519(
            firstIdentity.privateKey,
            remote::agent::offerTranscript(first->device.id, outsider->device.id,
                                           offerKey.publicKey, expiringNonce, "offer",
                                           TestOfferSdp));
        const auto expiring =
            devices.createSession(first->device, outsider->device.id, offerKey.publicKey,
                                  expiringNonce, expiringSignature, "offer", TestOfferSdp, {});
        require(expiring.has_value(), "expiry test offer was not created");
        fakeNow += 121;
        require(!devices.session(first->device, expiring->id), "expired session remained readable");
        require(!devices.answerSession(outsider->device, expiring->id, false, {},
                                       std::vector<unsigned char>(64, 0), {}, {}, {}),
                "expired session accepted an answer");
    }

    remote::server::DeviceStore reopened(databasePath, [&] { return fakeNow; });
    const auto persisted = reopened.authenticate(firstCredential);
    require(persisted && persisted->id == firstId, "device identity did not survive restart");
    require(reopened.heartbeat(firstId, {}), "reopened controller heartbeat failed");
    const auto remainingDevices = reopened.list(owner.id);
    const auto observer = std::find_if(
        remainingDevices.begin(), remainingDevices.end(),
        [](const remote::server::DeviceRecord &device) { return device.displayName == "Phone"; });
    remote::server::DeviceCapabilities observerCaps;
    observerCaps.screenCapture = true;
    require(observer != remainingDevices.end() && reopened.heartbeat(observer->id, observerCaps),
            "reopened controlled device heartbeat failed");
    const auto makeOffer = [&](unsigned char value) {
        const std::vector<unsigned char> key(32, value);
        const std::vector<unsigned char> nonce(32, static_cast<unsigned char>(value ^ 0x55));
        const auto signature = remote::agent::signEd25519(
            firstIdentity.privateKey,
            remote::agent::offerTranscript(persisted->id, observer->id, key, nonce, "offer",
                                           TestOfferSdp));
        return reopened.createSession(*persisted, observer->id, key, nonce, signature,
                                      "offer", TestOfferSdp,
                                      std::vector<remote::server::AgentCandidateDescription>{});
    };
    const auto resetSession = makeOffer(0x66);
    require(resetSession.has_value(), "password-reset session fixture was not created");
    for (int index = 0; index < 7; ++index) {
        require(makeOffer(static_cast<unsigned char>(0x70 + index)).has_value(),
                "active session quota rejected an allowed offer");
    }
    require(!makeOffer(0x7f), "active session quota allowed an unbounded ninth offer");
    accounts.resetOwnerPassword("another safe owner password");
    require(reopened.authenticate(firstCredential).has_value(),
            "password reset deleted paired device identity");
    const auto resetCancelled = reopened.session(*persisted, resetSession->id);
    require(resetCancelled && resetCancelled->state == remote::server::AgentSessionState::Cancelled,
            "password reset did not cancel active Agent authorization");
}

void apiDeviceSignalingExchange() {
    TemporaryDirectory directory;
    const auto databasePath = directory.path() / "accounts.sqlite3";
    remote::server::AccountStore accounts(databasePath, testHasher());
    accounts.createOwner("owner", "correct horse battery staple");
    remote::server::DeviceStore devices(databasePath);
    auto identity = remote::server::ServerIdentity::loadOrCreate(directory.path() / "identity.pem");
    remote::server::TurnCredentialService turn("relay.example.test", 3478,
                                               "0123456789abcdef0123456789abcdef");
    remote::server::ApiService api(accounts, devices, std::move(identity), &turn);

    const auto login =
        api.handle({"POST",
                    "/v1/auth/login",
                    R"({"username":"owner","password":"correct horse battery staple"})",
                    {},
                    "127.0.0.1"});
    require(login.status == 200, "API fixture login failed");
    const std::string ownerToken(
        boost::json::parse(login.body).as_object().at("accessToken").as_string());

    const auto enroll = [&](std::string_view name, std::string_view platform,
                            const std::vector<unsigned char> &key,
                            const bool screenCapture = true) {
        boost::json::object body;
        body["displayName"] = name;
        body["platform"] = platform;
        body["protocolVersion"] = 1;
        body["publicKey"] = base64(key);
        body["capabilities"] = {
            {"screenCapture", screenCapture}, {"clipboard", true}, {"monitorCount", 1}};
        const auto response = api.handle({"POST", "/v1/devices", boost::json::serialize(body),
                                          "Bearer " + ownerToken, "127.0.0.1"});
        require(response.status == 201, "API device enrollment failed");
        return boost::json::parse(response.body).as_object();
    };

    const auto controllerIdentity = remote::agent::generateEd25519KeyPair();
    const auto controlledIdentity = remote::agent::generateEd25519KeyPair();
    const auto observerIdentity = remote::agent::generateEd25519KeyPair();
    const auto controller = enroll("Controller", "linux", controllerIdentity.publicKey);
    const auto controlled = enroll("Controlled", "windows", controlledIdentity.publicKey);
    const auto observer = enroll("Observer", "android", observerIdentity.publicKey, false);
    const std::string controllerId(controller.at("id").as_string());
    const std::string controlledId(controlled.at("id").as_string());
    const std::string observerId(observer.at("id").as_string());
    const std::string controllerToken(controller.at("deviceToken").as_string());
    const std::string controlledToken(controlled.at("deviceToken").as_string());
    const std::string observerToken(observer.at("deviceToken").as_string());

    const auto unavailableEphemeral = remote::agent::generateX25519KeyPair();
    const std::vector<unsigned char> unavailableNonce(32, 0x71);
    const auto unavailableSignature = remote::agent::signEd25519(
        controllerIdentity.privateKey,
        remote::agent::offerTranscript(controllerId, observerId, unavailableEphemeral.publicKey,
                                       unavailableNonce, "offer", TestOfferSdp));
    boost::json::object unavailableOffer;
    unavailableOffer["controlledDeviceId"] = observerId;
    unavailableOffer["ephemeralPublicKey"] = base64(unavailableEphemeral.publicKey);
    unavailableOffer["nonce"] = base64(unavailableNonce);
    unavailableOffer["signature"] = base64(unavailableSignature);
    unavailableOffer["transportType"] = "offer";
    unavailableOffer["transportDescription"] = TestOfferSdp;
    const auto unavailable = api.handle(
        {"POST", "/v1/agent/sessions", boost::json::serialize(unavailableOffer),
         "Device " + controllerToken, "127.0.0.1"});
    require(unavailable.status == 404,
            "API offered a session to an online device without screen capture");

    const auto ice =
        api.handle({"GET", "/v1/agent/ice-config", {}, "Device " + controllerToken, "127.0.0.1"});
    require(ice.status == 200 && boost::json::parse(ice.body)
                                         .as_object()
                                         .at("iceServers")
                                         .as_array()
                                         .front()
                                         .as_object()
                                         .at("urls")
                                         .as_array()
                                         .size() == 3,
            "device did not receive temporary TURN credentials");

    const auto heartbeat =
        api.handle({"POST", "/v1/device/heartbeat",
                    R"({"screenCapture":true,"clipboard":true,"monitorCount":2})",
                    "Device " + controlledToken, "127.0.0.1"});
    require(heartbeat.status == 204, "device heartbeat endpoint failed");
    const auto list = api.handle({"GET", "/v1/devices", {}, "Bearer " + ownerToken, "127.0.0.1"});
    const auto listBody = boost::json::parse(list.body).as_object();
    const auto &listItems = listBody.at("devices").as_array();
    require(list.status == 200 && listItems.size() == 3, "owner API device list is incomplete");
    for (const auto &value : listItems) {
        const auto *busy = value.as_object().if_contains("busy");
        require(busy && busy->is_bool() && !busy->as_bool(),
                "fresh or offered API device was incorrectly marked busy");
    }

    boost::json::object offerBody;
    const auto offerEphemeral = remote::agent::generateX25519KeyPair();
    const std::vector<unsigned char> offerNonce(32, 0x7a);
    const auto offerSignature = remote::agent::signEd25519(
        controllerIdentity.privateKey,
        remote::agent::offerTranscript(controllerId, controlledId, offerEphemeral.publicKey,
                                       offerNonce, "offer", TestOfferSdp));
    offerBody["controlledDeviceId"] = controlledId;
    offerBody["ephemeralPublicKey"] = base64(offerEphemeral.publicKey);
    offerBody["nonce"] = base64(offerNonce);
    offerBody["signature"] = base64(offerSignature);
    offerBody["transportType"] = "offer";
    offerBody["transportDescription"] = TestOfferSdp;
    offerBody["candidates"] = {{{"candidate", "candidate:controller"}, {"mid", "0"}}};
    offerBody["controllerPublicKey"] = base64(std::vector<unsigned char>(32, 0xa1));
    offerBody["controlledPublicKey"] = base64(std::vector<unsigned char>(32, 0xb2));
    const auto offer = api.handle({"POST", "/v1/agent/sessions", boost::json::serialize(offerBody),
                                   "Device " + controllerToken, "127.0.0.1"});
    require(offer.status == 201, "session offer endpoint failed");
    const auto offerJson = boost::json::parse(offer.body).as_object();
    require(offerJson.at("controllerPublicKey").as_string() ==
                base64(controllerIdentity.publicKey) &&
                offerJson.at("controlledPublicKey").as_string() ==
                    base64(controlledIdentity.publicKey),
            "session create response did not use enrolled participant keys");
    const std::string sessionId(offerJson.at("id").as_string());

    const auto incoming =
        api.handle({"GET", "/v1/device/sessions", {}, "Device " + controlledToken, "127.0.0.1"});
    const auto incomingJson = boost::json::parse(incoming.body).as_object();
    const auto &incomingItems = incomingJson.at("sessions").as_array();
    require(incoming.status == 200 && incomingItems.size() == 1,
            "controlled device did not poll its incoming offer");
    require(incomingItems.front().as_object().at("controllerPublicKey").as_string() ==
                base64(controllerIdentity.publicKey) &&
                incomingItems.front().as_object().at("controlledPublicKey").as_string() ==
                    base64(controlledIdentity.publicKey),
            "incoming session response did not use enrolled participant keys");
    const auto forbidden = api.handle(
        {"GET", "/v1/agent/sessions/" + sessionId, {}, "Device " + observerToken, "127.0.0.1"});
    require(forbidden.status == 404, "non-participant read session signaling");

    boost::json::object answerBody;
    const auto answerEphemeral = remote::agent::generateX25519KeyPair();
    const auto answerSignature = remote::agent::signEd25519(
        controlledIdentity.privateKey,
        remote::agent::answerTranscript(sessionId, controllerId, controlledId,
                                        offerEphemeral.publicKey, offerNonce, true,
                                        answerEphemeral.publicKey, "offer", TestOfferSdp, "answer",
                                        TestAnswerSdp));
    answerBody["accepted"] = true;
    answerBody["ephemeralPublicKey"] = base64(answerEphemeral.publicKey);
    answerBody["signature"] = base64(answerSignature);
    answerBody["transportType"] = "answer";
    answerBody["transportDescription"] = TestAnswerSdp;
    answerBody["candidates"] = {{{"candidate", "candidate:controlled"}, {"mid", "0"}}};
    const auto answer =
        api.handle({"POST", "/v1/agent/sessions/" + sessionId + "/answer",
                    boost::json::serialize(answerBody), "Device " + controlledToken, "127.0.0.1"});
    require(answer.status == 204, "session answer endpoint failed");
    const auto replay =
        api.handle({"POST", "/v1/agent/sessions/" + sessionId + "/answer",
                    boost::json::serialize(answerBody), "Device " + controlledToken, "127.0.0.1"});
    require(replay.status == 409, "session answer replay was accepted");
    const auto exchanged = api.handle(
        {"GET", "/v1/agent/sessions/" + sessionId, {}, "Device " + controllerToken, "127.0.0.1"});
    const auto exchangedBody = boost::json::parse(exchanged.body).as_object();
    require(exchanged.status == 200 && exchangedBody.at("state") == "accepted" &&
                exchangedBody.at("candidates").as_array().size() == 2,
            "controller did not receive accepted answer and candidates");
    require(exchangedBody.at("controllerPublicKey").as_string() ==
                base64(controllerIdentity.publicKey) &&
                exchangedBody.at("controlledPublicKey").as_string() ==
                    base64(controlledIdentity.publicKey),
            "get-session response did not use enrolled participant keys");
    const auto busyList = api.handle({"GET", "/v1/devices", {}, "Bearer " + ownerToken,
                                      "127.0.0.1"});
    const auto busyListBody = boost::json::parse(busyList.body).as_object();
    const auto &busyItems = busyListBody.at("devices").as_array();
    const auto busyFor = [&](const boost::json::array &items, const std::string &id) {
        for (const auto &value : items) {
            const auto &entry = value.as_object();
            if (std::string(entry.at("id").as_string()) == id) {
                const auto *busy = entry.if_contains("busy");
                require(busy && busy->is_bool(), "API device busy field was missing");
                return busy->as_bool();
            }
        }
        require(false, "API device status lookup failed");
        return false;
    };
    require(busyList.status == 200 && busyFor(busyItems, controllerId) &&
                busyFor(busyItems, controlledId),
            "accepted API session did not mark both devices busy");

    const auto revoked = api.handle(
        {"DELETE", "/v1/devices/" + controlledId, {}, "Bearer " + ownerToken, "127.0.0.1"});
    require(revoked.status == 204, "owner could not revoke device through API");
    const auto revokedSession = api.handle(
        {"GET", "/v1/agent/sessions/" + sessionId, {}, "Device " + controllerToken, "127.0.0.1"});
    require(revokedSession.status == 404,
            "session with a revoked participant remained usable through the API");
    const auto afterRevoke =
        api.handle({"GET", "/v1/devices", {}, "Bearer " + ownerToken, "127.0.0.1"});
    const auto afterRevokeBody = boost::json::parse(afterRevoke.body).as_object();
    require(afterRevoke.status == 200 && !busyFor(afterRevokeBody.at("devices").as_array(),
                                                  controllerId),
            "revocation did not clear the controller busy status");
    const auto revokedHeartbeat =
        api.handle({"POST", "/v1/device/heartbeat", R"({"monitorCount":1})",
                    "Device " + controlledToken, "127.0.0.1"});
    require(revokedHeartbeat.status == 401, "revoked API device credential remained usable");
    require(!controllerId.empty(), "controller id was not returned");
}

void malformedSessionIdentityFailsClosed() {
    TemporaryDirectory directory;
    const auto databasePath = directory.path() / "accounts.sqlite3";
    remote::server::AccountStore accounts(databasePath, testHasher());
    accounts.createOwner("owner", "correct horse battery staple");
    const auto owner = *accounts.authenticate("owner", "correct horse battery staple");
    const auto controllerIdentity = remote::agent::generateEd25519KeyPair();
    const auto controlledIdentity = remote::agent::generateEd25519KeyPair();
    std::string controllerToken;
    std::string controlledToken;
    std::string controllerId;
    std::string sessionId;
    {
        remote::server::DeviceStore devices(databasePath, [] { return 1'000; });
        const auto controller =
            devices.enroll(owner.id, "Controller", "linux", 1, controllerIdentity.publicKey, {});
        remote::server::DeviceCapabilities controlledCaps;
        controlledCaps.screenCapture = true;
        const auto controlled =
            devices.enroll(owner.id, "Controlled", "windows", 1, controlledIdentity.publicKey,
                           controlledCaps);
        require(controller && controlled, "malformed identity fixture enrollment failed");
        controllerToken = controller->credential;
        controlledToken = controlled->credential;
        controllerId = controller->device.id;
        require(devices.heartbeat(controller->device.id, {}) &&
                    devices.heartbeat(controlled->device.id, controlledCaps),
                "malformed identity fixture heartbeat failed");
        const auto ephemeral = remote::agent::generateX25519KeyPair();
        const std::vector<unsigned char> nonce(32, 0x6a);
        const auto signature = remote::agent::signEd25519(
            controllerIdentity.privateKey,
            remote::agent::offerTranscript(controller->device.id, controlled->device.id,
                                           ephemeral.publicKey, nonce, "offer", TestOfferSdp));
        const auto session = devices.createSession(controller->device, controlled->device.id,
                                                   ephemeral.publicKey, nonce, signature, "offer",
                                                   TestOfferSdp, {});
        require(session.has_value(), "malformed identity fixture session creation failed");
        sessionId = session->id;
    }

    sqlite3 *database = nullptr;
    require(sqlite3_open_v2(databasePath.c_str(), &database,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK,
            "malformed identity fixture database did not reopen");
    const std::string sql = "UPDATE devices SET public_key=x'00' WHERE id='" + controllerId + "';";
    char *error = nullptr;
    require(sqlite3_exec(database, sql.c_str(), nullptr, nullptr, &error) == SQLITE_OK,
            error ? error : "malformed identity fixture update failed");
    sqlite3_free(error);
    sqlite3_close(database);

    remote::server::DeviceStore reopened(databasePath, [] { return 1'000; });
    const auto controller = reopened.authenticate(controllerToken);
    const auto controlled = reopened.authenticate(controlledToken);
    require(controller && controlled, "malformed identity fixture credentials were lost");
    require(!reopened.session(*controlled, sessionId) && reopened.incomingSessions(*controlled).empty(),
            "malformed participant key produced a usable session");
}

} // namespace

int main() {
    try {
        agentCryptoHandshake();
        turnCredentialIssuance();
        identityPersists();
        ownerAuthenticationAndReset();
        apiLoginLifecycle();
        apiFirstRunOwnerBinding();
        apiRateLimitsInvalidPasswords();
        devicePresenceAndSignaling();
        apiDeviceSignalingExchange();
        malformedSessionIdentityFailsClosed();
        std::cout << "All PlaDesk server tests passed\n";
        return 0;
    } catch (const std::exception &exception) {
        std::cerr << "PlaDesk server test failure: " << exception.what() << '\n';
        return 1;
    }
}
