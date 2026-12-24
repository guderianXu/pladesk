#include "remote/server/DeviceStore.h"

#include "AgentCrypto.h"

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <span>
#include <stdexcept>

namespace remote::server {
namespace {

class Statement {
  public:
    Statement(sqlite3 *database, const char *sql) {
        if (sqlite3_prepare_v2(database, sql, -1, &m_statement, nullptr) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(database));
    }
    ~Statement() {
        sqlite3_finalize(m_statement);
    }
    Statement(const Statement &) = delete;
    Statement &operator=(const Statement &) = delete;
    [[nodiscard]] sqlite3_stmt *get() const noexcept {
        return m_statement;
    }

  private:
    sqlite3_stmt *m_statement = nullptr;
};

void execute(sqlite3 *database, const char *sql) {
    char *message = nullptr;
    if (sqlite3_exec(database, sql, nullptr, nullptr, &message) != SQLITE_OK) {
        const std::string detail = message ? message : sqlite3_errmsg(database);
        sqlite3_free(message);
        throw std::runtime_error(detail);
    }
}

void done(sqlite3 *database, sqlite3_stmt *statement) {
    if (sqlite3_step(statement) != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(database));
}

void bindText(sqlite3 *database, sqlite3_stmt *statement, int index, std::string_view value) {
    if (sqlite3_bind_text(statement, index, value.data(), static_cast<int>(value.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(database));
}

void bindBlob(sqlite3 *database, sqlite3_stmt *statement, int index,
              std::span<const unsigned char> value) {
    if (sqlite3_bind_blob(statement, index, value.data(), static_cast<int>(value.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(database));
}

std::vector<unsigned char> blob(sqlite3_stmt *statement, int column) {
    const auto *data = static_cast<const unsigned char *>(sqlite3_column_blob(statement, column));
    const int size = sqlite3_column_bytes(statement, column);
    return data && size > 0 ? std::vector<unsigned char>(data, data + size)
                            : std::vector<unsigned char>{};
}

std::string text(sqlite3_stmt *statement, int column) {
    const auto *value = reinterpret_cast<const char *>(sqlite3_column_text(statement, column));
    return value ? value : "";
}

std::array<unsigned char, SHA256_DIGEST_LENGTH> credentialHash(std::string_view credential) {
    std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
    SHA256(reinterpret_cast<const unsigned char *>(credential.data()), credential.size(),
           digest.data());
    return digest;
}

std::string randomUrlToken(std::size_t byteCount) {
    std::vector<unsigned char> random(byteCount);
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1)
        throw std::runtime_error("Unable to generate device credential");
    std::string encoded(4 * ((random.size() + 2) / 3), '\0');
    const int size = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(encoded.data()),
                                     random.data(), static_cast<int>(random.size()));
    if (size <= 0)
        throw std::runtime_error("Unable to encode device credential");
    encoded.resize(static_cast<std::size_t>(size));
    std::replace(encoded.begin(), encoded.end(), '+', '-');
    std::replace(encoded.begin(), encoded.end(), '/', '_');
    while (!encoded.empty() && encoded.back() == '=')
        encoded.pop_back();
    return encoded;
}

std::string randomId() {
    std::array<unsigned char, 16> random{};
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1)
        throw std::runtime_error("Unable to generate object identifier");
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(32);
    for (const auto byte : random) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 0x0f]);
    }
    return result;
}

AgentSessionState stateFromText(std::string_view state) {
    if (state == "accepted")
        return AgentSessionState::Accepted;
    if (state == "rejected")
        return AgentSessionState::Rejected;
    if (state == "cancelled")
        return AgentSessionState::Cancelled;
    return AgentSessionState::Offered;
}

bool columnExists(sqlite3 *database, std::string_view table, std::string_view column) {
    const std::string sql = "PRAGMA table_info(" + std::string(table) + ");";
    Statement statement(database, sql.c_str());
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        if (text(statement.get(), 1) == column)
            return true;
    }
    return false;
}

void addColumnIfMissing(sqlite3 *database, std::string_view table, std::string_view column,
                        std::string_view declaration) {
    if (columnExists(database, table, column))
        return;
    const std::string sql = "ALTER TABLE " + std::string(table) + " ADD COLUMN " +
                            std::string(column) + " " + std::string(declaration) + ";";
    execute(database, sql.c_str());
}

} // namespace

DeviceStore::DeviceStore(const std::filesystem::path &databasePath, Clock clock)
    : m_clock(std::move(clock)) {
    if (!m_clock) {
        m_clock = [] {
            return std::chrono::duration_cast<std::chrono::seconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        };
    }
    if (sqlite3_open_v2(databasePath.c_str(), &m_database,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        const std::string detail = m_database ? sqlite3_errmsg(m_database) : "unknown SQLite error";
        if (m_database)
            sqlite3_close(m_database);
        m_database = nullptr;
        throw std::runtime_error("Unable to open device database: " + detail);
    }
    sqlite3_busy_timeout(m_database, 5'000);
    initializeSchema();
}

DeviceStore::~DeviceStore() {
    if (m_database)
        sqlite3_close(m_database);
}

void DeviceStore::initializeSchema() {
    execute(m_database, "PRAGMA journal_mode=WAL;");
    execute(m_database, "PRAGMA foreign_keys=ON;");
    execute(m_database,
            "CREATE TABLE IF NOT EXISTS devices ("
            "id TEXT PRIMARY KEY, account_id INTEGER NOT NULL REFERENCES accounts(id),"
            "credential_hash BLOB NOT NULL UNIQUE, public_key BLOB NOT NULL UNIQUE,"
            "display_name TEXT NOT NULL, platform TEXT NOT NULL, protocol_version INTEGER NOT NULL,"
            "screen_capture INTEGER NOT NULL, audio_playback INTEGER NOT NULL,"
            "audio_capture INTEGER NOT NULL, clipboard INTEGER NOT NULL,"
            "file_transfer INTEGER NOT NULL, native_gamepad INTEGER NOT NULL,"
            "monitor_count INTEGER NOT NULL, created_at INTEGER NOT NULL,"
            "last_seen_at INTEGER, revoked_at INTEGER"
            ");");
    execute(m_database,
            "CREATE TABLE IF NOT EXISTS agent_sessions ("
            "id TEXT PRIMARY KEY, account_id INTEGER NOT NULL REFERENCES accounts(id),"
            "controller_device_id TEXT NOT NULL REFERENCES devices(id),"
            "controlled_device_id TEXT NOT NULL REFERENCES devices(id),"
            "state TEXT NOT NULL CHECK(state IN ('offered','accepted','rejected','cancelled')),"
            "offer_ephemeral_key BLOB NOT NULL, offer_nonce BLOB NOT NULL,"
            "offer_signature BLOB NOT NULL, offer_transport_type TEXT NOT NULL,"
            "offer_transport_description TEXT NOT NULL, answer_ephemeral_key BLOB,"
            "answer_signature BLOB, answer_transport_type TEXT, answer_transport_description TEXT,"
            "created_at INTEGER NOT NULL, expires_at INTEGER NOT NULL"
            ");");
    addColumnIfMissing(m_database, "agent_sessions", "offer_nonce", "BLOB");
    addColumnIfMissing(m_database, "agent_sessions", "offer_signature", "BLOB");
    addColumnIfMissing(m_database, "agent_sessions", "answer_signature", "BLOB");
    addColumnIfMissing(m_database, "agent_sessions", "offer_transport_type",
                       "TEXT NOT NULL DEFAULT ''");
    addColumnIfMissing(m_database, "agent_sessions", "offer_transport_description",
                       "TEXT NOT NULL DEFAULT ''");
    addColumnIfMissing(m_database, "agent_sessions", "answer_transport_type", "TEXT");
    addColumnIfMissing(m_database, "agent_sessions", "answer_transport_description", "TEXT");
    execute(m_database,
            "CREATE TABLE IF NOT EXISTS agent_candidates ("
            "sequence INTEGER PRIMARY KEY AUTOINCREMENT,"
            "session_id TEXT NOT NULL REFERENCES agent_sessions(id) ON DELETE CASCADE,"
            "sender_device_id TEXT NOT NULL REFERENCES devices(id), candidate TEXT NOT NULL,"
            "mid TEXT NOT NULL DEFAULT '0',"
            "created_at INTEGER NOT NULL, UNIQUE(session_id, sender_device_id, candidate)"
            ");");
    addColumnIfMissing(m_database, "agent_candidates", "mid", "TEXT NOT NULL DEFAULT '0'");
    execute(m_database, "CREATE INDEX IF NOT EXISTS agent_sessions_target "
                        "ON agent_sessions(controlled_device_id, expires_at);");
}

std::optional<DeviceEnrollment> DeviceStore::enroll(const std::int64_t accountId,
                                                    const std::string_view displayName,
                                                    const std::string_view platform,
                                                    const std::uint32_t protocolVersion,
                                                    const std::vector<unsigned char> &publicKey,
                                                    const DeviceCapabilities &capabilities) {
    if (!validDisplayName(displayName) || !validPlatform(platform) || protocolVersion != 1 ||
        publicKey.size() != 32 || capabilities.monitorCount > 32)
        throw std::invalid_argument("Invalid device enrollment");
    DeviceEnrollment enrollment;
    enrollment.device = {randomId(),
                         accountId,
                         std::string(displayName),
                         std::string(platform),
                         protocolVersion,
                         publicKey,
                         capabilities,
                         now(),
                         true,
                         false};
    enrollment.credential = randomUrlToken(32);
    const auto hash = credentialHash(enrollment.credential);

    std::lock_guard lock(m_mutex);
    Statement statement(
        m_database,
        "INSERT INTO devices(id,account_id,credential_hash,public_key,display_name,platform,"
        "protocol_version,screen_capture,audio_playback,audio_capture,clipboard,file_transfer,"
        "native_gamepad,monitor_count,created_at,last_seen_at) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);");
    bindText(m_database, statement.get(), 1, enrollment.device.id);
    sqlite3_bind_int64(statement.get(), 2, accountId);
    bindBlob(m_database, statement.get(), 3, hash);
    bindBlob(m_database, statement.get(), 4, publicKey);
    bindText(m_database, statement.get(), 5, displayName);
    bindText(m_database, statement.get(), 6, platform);
    sqlite3_bind_int(statement.get(), 7, static_cast<int>(protocolVersion));
    sqlite3_bind_int(statement.get(), 8, capabilities.screenCapture);
    sqlite3_bind_int(statement.get(), 9, capabilities.audioPlayback);
    sqlite3_bind_int(statement.get(), 10, capabilities.audioCapture);
    sqlite3_bind_int(statement.get(), 11, capabilities.clipboard);
    sqlite3_bind_int(statement.get(), 12, capabilities.fileTransfer);
    sqlite3_bind_int(statement.get(), 13, capabilities.nativeGamepad);
    sqlite3_bind_int(statement.get(), 14, static_cast<int>(capabilities.monitorCount));
    sqlite3_bind_int64(statement.get(), 15, enrollment.device.lastSeenAt);
    sqlite3_bind_int64(statement.get(), 16, enrollment.device.lastSeenAt);
    const int result = sqlite3_step(statement.get());
    if (result == SQLITE_CONSTRAINT)
        return std::nullopt;
    if (result != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(m_database));
    return enrollment;
}

DeviceRecord DeviceStore::readDevice(void *rawStatement, const int first) const {
    auto *statement = static_cast<sqlite3_stmt *>(rawStatement);
    DeviceRecord result;
    result.id = text(statement, first);
    result.accountId = sqlite3_column_int64(statement, first + 1);
    result.displayName = text(statement, first + 2);
    result.platform = text(statement, first + 3);
    result.protocolVersion = static_cast<std::uint32_t>(sqlite3_column_int(statement, first + 4));
    result.publicKey = blob(statement, first + 5);
    result.capabilities.screenCapture = sqlite3_column_int(statement, first + 6) != 0;
    result.capabilities.audioPlayback = sqlite3_column_int(statement, first + 7) != 0;
    result.capabilities.audioCapture = sqlite3_column_int(statement, first + 8) != 0;
    result.capabilities.clipboard = sqlite3_column_int(statement, first + 9) != 0;
    result.capabilities.fileTransfer = sqlite3_column_int(statement, first + 10) != 0;
    result.capabilities.nativeGamepad = sqlite3_column_int(statement, first + 11) != 0;
    result.capabilities.monitorCount =
        static_cast<std::uint32_t>(sqlite3_column_int(statement, first + 12));
    result.lastSeenAt = sqlite3_column_int64(statement, first + 13);
    const auto current = now();
    result.online = result.lastSeenAt > 0 && current - result.lastSeenAt <= OnlineLeaseSeconds;
    result.busy = result.online && sqlite3_column_int(statement, first + 14) != 0;
    return result;
}

std::optional<DeviceRecord> DeviceStore::authenticate(const std::string_view credential) const {
    if (credential.size() < 32 || credential.size() > 128)
        return std::nullopt;
    const auto hash = credentialHash(credential);
    std::lock_guard lock(m_mutex);
    Statement statement(
        m_database,
        "SELECT id,account_id,display_name,platform,protocol_version,public_key,screen_capture,"
        "audio_playback,audio_capture,clipboard,file_transfer,native_gamepad,monitor_count,"
        "COALESCE(last_seen_at,0),"
        "CASE WHEN EXISTS (SELECT 1 FROM agent_sessions AS active_session "
        "WHERE active_session.expires_at>? AND active_session.state='accepted' "
        "AND (active_session.controller_device_id=devices.id "
        "OR active_session.controlled_device_id=devices.id)) THEN 1 ELSE 0 END "
        "FROM devices WHERE credential_hash=? AND revoked_at IS NULL;");
    sqlite3_bind_int64(statement.get(), 1, now());
    bindBlob(m_database, statement.get(), 2, hash);
    return sqlite3_step(statement.get()) == SQLITE_ROW
               ? std::optional<DeviceRecord>(readDevice(statement.get(), 0))
               : std::nullopt;
}

std::vector<DeviceRecord> DeviceStore::list(const std::int64_t accountId) const {
    std::lock_guard lock(m_mutex);
    Statement statement(
        m_database,
        "SELECT id,account_id,display_name,platform,protocol_version,public_key,screen_capture,"
        "audio_playback,audio_capture,clipboard,file_transfer,native_gamepad,monitor_count,"
        "COALESCE(last_seen_at,0),"
        "CASE WHEN EXISTS (SELECT 1 FROM agent_sessions AS active_session "
        "WHERE active_session.expires_at>? AND active_session.state='accepted' "
        "AND (active_session.controller_device_id=devices.id "
        "OR active_session.controlled_device_id=devices.id)) THEN 1 ELSE 0 END "
        "FROM devices WHERE account_id=? AND revoked_at IS NULL "
        "ORDER BY display_name COLLATE NOCASE,id;");
    sqlite3_bind_int64(statement.get(), 1, now());
    sqlite3_bind_int64(statement.get(), 2, accountId);
    std::vector<DeviceRecord> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW)
        result.push_back(readDevice(statement.get(), 0));
    return result;
}

bool DeviceStore::heartbeat(const std::string_view deviceId,
                            const DeviceCapabilities &capabilities) {
    if (capabilities.monitorCount > 32)
        return false;
    std::lock_guard lock(m_mutex);
    Statement statement(
        m_database,
        "UPDATE devices SET screen_capture=?,audio_playback=?,audio_capture=?,clipboard=?,"
        "file_transfer=?,native_gamepad=?,monitor_count=?,last_seen_at=? "
        "WHERE id=? AND revoked_at IS NULL;");
    sqlite3_bind_int(statement.get(), 1, capabilities.screenCapture);
    sqlite3_bind_int(statement.get(), 2, capabilities.audioPlayback);
    sqlite3_bind_int(statement.get(), 3, capabilities.audioCapture);
    sqlite3_bind_int(statement.get(), 4, capabilities.clipboard);
    sqlite3_bind_int(statement.get(), 5, capabilities.fileTransfer);
    sqlite3_bind_int(statement.get(), 6, capabilities.nativeGamepad);
    sqlite3_bind_int(statement.get(), 7, static_cast<int>(capabilities.monitorCount));
    sqlite3_bind_int64(statement.get(), 8, now());
    bindText(m_database, statement.get(), 9, deviceId);
    done(m_database, statement.get());
    return sqlite3_changes(m_database) == 1;
}

bool DeviceStore::rename(const std::int64_t accountId, const std::string_view deviceId,
                         const std::string_view displayName) {
    if (!validDisplayName(displayName))
        return false;
    std::lock_guard lock(m_mutex);
    Statement statement(m_database,
                        "UPDATE devices SET display_name=? WHERE id=? AND account_id=? AND "
                        "revoked_at IS NULL;");
    bindText(m_database, statement.get(), 1, displayName);
    bindText(m_database, statement.get(), 2, deviceId);
    sqlite3_bind_int64(statement.get(), 3, accountId);
    done(m_database, statement.get());
    return sqlite3_changes(m_database) == 1;
}

bool DeviceStore::revoke(const std::int64_t accountId, const std::string_view deviceId) {
    std::lock_guard lock(m_mutex);
    execute(m_database, "BEGIN IMMEDIATE;");
    try {
        Statement device(m_database,
                         "UPDATE devices SET revoked_at=? WHERE id=? AND account_id=? AND "
                         "revoked_at IS NULL;");
        sqlite3_bind_int64(device.get(), 1, now());
        bindText(m_database, device.get(), 2, deviceId);
        sqlite3_bind_int64(device.get(), 3, accountId);
        done(m_database, device.get());
        const bool changed = sqlite3_changes(m_database) == 1;
        if (changed) {
            Statement sessions(m_database,
                               "UPDATE agent_sessions SET state='cancelled' WHERE account_id=? AND "
                               "(controller_device_id=? OR controlled_device_id=?) AND state IN "
                               "('offered','accepted');");
            sqlite3_bind_int64(sessions.get(), 1, accountId);
            bindText(m_database, sessions.get(), 2, deviceId);
            bindText(m_database, sessions.get(), 3, deviceId);
            done(m_database, sessions.get());
        }
        execute(m_database, "COMMIT;");
        return changed;
    } catch (...) {
        sqlite3_exec(m_database, "ROLLBACK;", nullptr, nullptr, nullptr);
        throw;
    }
}

std::optional<AgentSession> DeviceStore::createSession(
    const DeviceRecord &controller, const std::string_view controlledDeviceId,
    const std::vector<unsigned char> &ephemeralKey, const std::vector<unsigned char> &nonce,
    const std::vector<unsigned char> &signature, const std::string_view transportType,
    const std::string_view transportDescription,
    const std::vector<AgentCandidateDescription> &candidates) {
    if (controller.id == controlledDeviceId || ephemeralKey.size() != 32 || nonce.size() != 32 ||
        signature.size() != 64 || candidates.size() > 32 ||
        !validTransportDescription(transportType, transportDescription) ||
        transportType != "offer" ||
        !std::all_of(candidates.begin(), candidates.end(), [](const auto &candidate) {
            return validCandidate(candidate);
        }))
        return std::nullopt;
    std::lock_guard lock(m_mutex);
    std::vector<unsigned char> controllerPublicKey;
    {
        Statement identity(m_database,
                           "SELECT public_key FROM devices WHERE id=? AND account_id=? AND "
                           "revoked_at IS NULL;");
        bindText(m_database, identity.get(), 1, controller.id);
        sqlite3_bind_int64(identity.get(), 2, controller.accountId);
        if (sqlite3_step(identity.get()) != SQLITE_ROW)
            return std::nullopt;
        controllerPublicKey = blob(identity.get(), 0);
        if (controllerPublicKey.size() != 32)
            return std::nullopt;
    }
    const auto transcript =
        remote::agent::offerTranscript(controller.id, controlledDeviceId, ephemeralKey, nonce,
                                       transportType, transportDescription);
    if (!remote::agent::verifyEd25519(controllerPublicKey, transcript, signature))
        return std::nullopt;
    {
        Statement expired(m_database, "DELETE FROM agent_sessions WHERE expires_at<=?;");
        sqlite3_bind_int64(expired.get(), 1, now());
        done(m_database, expired.get());
    }
    {
        Statement active(m_database,
                         "SELECT COUNT(*) FROM agent_sessions WHERE controller_device_id=? "
                         "AND state IN ('offered','accepted') AND expires_at>?;");
        bindText(m_database, active.get(), 1, controller.id);
        sqlite3_bind_int64(active.get(), 2, now());
        if (sqlite3_step(active.get()) != SQLITE_ROW || sqlite3_column_int(active.get(), 0) >= 8)
            return std::nullopt;
    }
    std::vector<unsigned char> controlledPublicKey;
    {
        Statement target(m_database,
                         "SELECT public_key FROM devices WHERE id=? AND account_id=? AND "
                         "revoked_at IS NULL AND screen_capture=1 AND last_seen_at>=?;");
        bindText(m_database, target.get(), 1, controlledDeviceId);
        sqlite3_bind_int64(target.get(), 2, controller.accountId);
        sqlite3_bind_int64(target.get(), 3, now() - OnlineLeaseSeconds);
        if (sqlite3_step(target.get()) != SQLITE_ROW)
            return std::nullopt;
        controlledPublicKey = blob(target.get(), 0);
        if (controlledPublicKey.size() != 32)
            return std::nullopt;
    }

    AgentSession result;
    result.id = randomId();
    result.controllerDeviceId = controller.id;
    result.controlledDeviceId = controlledDeviceId;
    result.controllerPublicKey = std::move(controllerPublicKey);
    result.controlledPublicKey = std::move(controlledPublicKey);
    result.offerEphemeralKey = ephemeralKey;
    result.offerNonce = nonce;
    result.offerSignature = signature;
    result.offerTransportType = transportType;
    result.offerTransportDescription = transportDescription;
    result.expiresAt = now() + SessionLifetimeSeconds;
    execute(m_database, "BEGIN IMMEDIATE;");
    try {
        Statement insert(m_database,
                         "INSERT INTO agent_sessions(id,account_id,controller_device_id,"
                         "controlled_device_id,state,offer_ephemeral_key,offer_nonce,"
                         "offer_signature,offer_transport_type,offer_transport_description,"
                         "created_at,expires_at) VALUES(?,?,?,?,'offered',?,?,?,?,?,?,?);");
        bindText(m_database, insert.get(), 1, result.id);
        sqlite3_bind_int64(insert.get(), 2, controller.accountId);
        bindText(m_database, insert.get(), 3, controller.id);
        bindText(m_database, insert.get(), 4, controlledDeviceId);
        bindBlob(m_database, insert.get(), 5, ephemeralKey);
        bindBlob(m_database, insert.get(), 6, nonce);
        bindBlob(m_database, insert.get(), 7, signature);
        bindText(m_database, insert.get(), 8, transportType);
        bindText(m_database, insert.get(), 9, transportDescription);
        sqlite3_bind_int64(insert.get(), 10, now());
        sqlite3_bind_int64(insert.get(), 11, result.expiresAt);
        done(m_database, insert.get());
        insertCandidates(result.id, controller.id, candidates);
        execute(m_database, "COMMIT;");
        loadCandidates(result);
    } catch (...) {
        sqlite3_exec(m_database, "ROLLBACK;", nullptr, nullptr, nullptr);
        throw;
    }
    return result;
}

std::optional<AgentSession> DeviceStore::readSession(void *rawStatement) const {
    auto *statement = static_cast<sqlite3_stmt *>(rawStatement);
    AgentSession result;
    result.id = text(statement, 0);
    result.controllerDeviceId = text(statement, 1);
    result.controlledDeviceId = text(statement, 2);
    result.controllerPublicKey = blob(statement, 14);
    result.controlledPublicKey = blob(statement, 15);
    if (result.controllerPublicKey.size() != 32 || result.controlledPublicKey.size() != 32)
        return std::nullopt;
    result.participantsRevoked = sqlite3_column_int(statement, 16) != 0 ||
                                sqlite3_column_int(statement, 17) != 0;
    if (result.participantsRevoked) {
        result.controllerPublicKey.clear();
        result.controlledPublicKey.clear();
    }
    result.state = stateFromText(text(statement, 3));
    result.offerEphemeralKey = blob(statement, 4);
    result.offerNonce = blob(statement, 5);
    result.offerSignature = blob(statement, 6);
    result.offerTransportType = text(statement, 7);
    result.offerTransportDescription = text(statement, 8);
    result.answerEphemeralKey = blob(statement, 9);
    result.answerSignature = blob(statement, 10);
    result.answerTransportType = text(statement, 11);
    result.answerTransportDescription = text(statement, 12);
    result.expiresAt = sqlite3_column_int64(statement, 13);
    return result;
}

void DeviceStore::loadCandidates(AgentSession &session) const {
    Statement statement(m_database,
                        "SELECT sequence,sender_device_id,candidate,mid FROM agent_candidates "
                        "WHERE session_id=? ORDER BY sequence;");
    bindText(m_database, statement.get(), 1, session.id);
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        session.candidates.push_back({sqlite3_column_int64(statement.get(), 0),
                                      text(statement.get(), 1), text(statement.get(), 2),
                                      text(statement.get(), 3)});
    }
}

std::vector<AgentSession> DeviceStore::incomingSessions(const DeviceRecord &device) const {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database,
                        "SELECT sessions.id,sessions.controller_device_id,"
                        "sessions.controlled_device_id,sessions.state,"
                        "sessions.offer_ephemeral_key,sessions.offer_nonce,"
                        "sessions.offer_signature,sessions.offer_transport_type,"
                        "sessions.offer_transport_description,sessions.answer_ephemeral_key,"
                        "sessions.answer_signature,sessions.answer_transport_type,"
                        "sessions.answer_transport_description,sessions.expires_at,"
                        "controller.public_key,controlled.public_key,"
                        "controller.revoked_at IS NOT NULL,controlled.revoked_at IS NOT NULL "
                        "FROM agent_sessions AS sessions "
                        "JOIN devices AS controller ON controller.id=sessions.controller_device_id "
                        "AND controller.account_id=sessions.account_id AND controller.revoked_at IS NULL "
                        "JOIN devices AS controlled ON controlled.id=sessions.controlled_device_id "
                        "AND controlled.account_id=sessions.account_id AND controlled.revoked_at IS NULL "
                        "WHERE sessions.controlled_device_id=? AND sessions.expires_at>? "
                        "AND sessions.state='offered' ORDER BY sessions.created_at;");
    bindText(m_database, statement.get(), 1, device.id);
    sqlite3_bind_int64(statement.get(), 2, now());
    std::vector<AgentSession> result;
    while (sqlite3_step(statement.get()) == SQLITE_ROW) {
        auto item = readSession(statement.get());
        if (!item)
            continue;
        loadCandidates(*item);
        result.push_back(std::move(*item));
    }
    return result;
}

std::optional<AgentSession> DeviceStore::session(const DeviceRecord &device,
                                                 const std::string_view sessionId) const {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database,
                        "SELECT sessions.id,sessions.controller_device_id,"
                        "sessions.controlled_device_id,sessions.state,"
                        "sessions.offer_ephemeral_key,sessions.offer_nonce,"
                        "sessions.offer_signature,sessions.offer_transport_type,"
                        "sessions.offer_transport_description,sessions.answer_ephemeral_key,"
                        "sessions.answer_signature,sessions.answer_transport_type,"
                        "sessions.answer_transport_description,sessions.expires_at,"
                        "controller.public_key,controlled.public_key,"
                        "controller.revoked_at IS NOT NULL,controlled.revoked_at IS NOT NULL "
                        "FROM agent_sessions AS sessions "
                        "JOIN devices AS controller ON controller.id=sessions.controller_device_id "
                        "AND controller.account_id=sessions.account_id "
                        "JOIN devices AS controlled ON controlled.id=sessions.controlled_device_id "
                        "AND controlled.account_id=sessions.account_id "
                        "WHERE sessions.id=? AND sessions.account_id=? AND ("
                        "sessions.controller_device_id=? OR sessions.controlled_device_id=?) "
                        "AND sessions.expires_at>?;");
    bindText(m_database, statement.get(), 1, sessionId);
    sqlite3_bind_int64(statement.get(), 2, device.accountId);
    bindText(m_database, statement.get(), 3, device.id);
    bindText(m_database, statement.get(), 4, device.id);
    sqlite3_bind_int64(statement.get(), 5, now());
    if (sqlite3_step(statement.get()) != SQLITE_ROW)
        return std::nullopt;
    auto result = readSession(statement.get());
    if (!result)
        return std::nullopt;
    loadCandidates(*result);
    return result;
}

void DeviceStore::insertCandidates(const std::string_view sessionId,
                                   const std::string_view senderDeviceId,
                                   const std::vector<AgentCandidateDescription> &candidates) {
    for (const auto &candidate : candidates) {
        Statement statement(m_database,
                            "INSERT OR IGNORE INTO agent_candidates(session_id,sender_device_id,"
                            "candidate,mid,created_at) VALUES(?,?,?,?,?);");
        bindText(m_database, statement.get(), 1, sessionId);
        bindText(m_database, statement.get(), 2, senderDeviceId);
        bindText(m_database, statement.get(), 3, candidate.value);
        bindText(m_database, statement.get(), 4, candidate.mid);
        sqlite3_bind_int64(statement.get(), 5, now());
        done(m_database, statement.get());
    }
}

bool DeviceStore::answerSession(const DeviceRecord &device, const std::string_view sessionId,
                                const bool accepted, const std::vector<unsigned char> &ephemeralKey,
                                const std::vector<unsigned char> &signature,
                                const std::string_view transportType,
                                const std::string_view transportDescription,
                                const std::vector<AgentCandidateDescription> &candidates) {
    if ((accepted && ephemeralKey.size() != 32) ||
        (!accepted && (!ephemeralKey.empty() || !candidates.empty())) || candidates.size() > 32 ||
        signature.size() != 64 ||
        (accepted && (!validTransportDescription(transportType, transportDescription) ||
                      transportType != "answer")) ||
        (!accepted && (!transportType.empty() || !transportDescription.empty())) ||
        !std::all_of(candidates.begin(), candidates.end(), [](const auto &candidate) {
            return validCandidate(candidate);
        }))
        return false;
    std::lock_guard lock(m_mutex);
    std::vector<unsigned char> devicePublicKey;
    {
        Statement identity(m_database,
                           "SELECT public_key FROM devices WHERE id=? AND account_id=? AND "
                           "revoked_at IS NULL;");
        bindText(m_database, identity.get(), 1, device.id);
        sqlite3_bind_int64(identity.get(), 2, device.accountId);
        if (sqlite3_step(identity.get()) != SQLITE_ROW)
            return false;
        devicePublicKey = blob(identity.get(), 0);
        if (devicePublicKey.size() != 32)
            return false;
    }
    execute(m_database, "BEGIN IMMEDIATE;");
    try {
        Statement offered(m_database,
                          "SELECT controller_device_id,controlled_device_id,offer_ephemeral_key,"
                          "offer_nonce,offer_transport_type,offer_transport_description "
                          "FROM agent_sessions WHERE id=? AND controlled_device_id=? "
                          "AND state='offered' AND expires_at>?;");
        bindText(m_database, offered.get(), 1, sessionId);
        bindText(m_database, offered.get(), 2, device.id);
        sqlite3_bind_int64(offered.get(), 3, now());
        if (sqlite3_step(offered.get()) != SQLITE_ROW) {
            execute(m_database, "ROLLBACK;");
            return false;
        }
        const std::string controllerId = text(offered.get(), 0);
        const std::string controlledId = text(offered.get(), 1);
        const auto offerKey = blob(offered.get(), 2);
        const auto offerNonce = blob(offered.get(), 3);
        const auto offerTransportType = text(offered.get(), 4);
        const auto offerTransportDescription = text(offered.get(), 5);
        const std::vector<unsigned char> rejectedKey(32, 0);
        const auto &answerKey = accepted ? ephemeralKey : rejectedKey;
        const auto transcript = remote::agent::answerTranscript(
            sessionId, controllerId, controlledId, offerKey, offerNonce, accepted, answerKey,
            offerTransportType, offerTransportDescription, transportType, transportDescription);
        if (!remote::agent::verifyEd25519(devicePublicKey, transcript, signature)) {
            execute(m_database, "ROLLBACK;");
            return false;
        }
        Statement statement(m_database,
                            "UPDATE agent_sessions SET state=?,answer_ephemeral_key=?,"
                            "answer_signature=?,answer_transport_type=?,"
                            "answer_transport_description=? WHERE id=? "
                            "AND controlled_device_id=? AND state='offered' AND expires_at>?;");
        bindText(m_database, statement.get(), 1, accepted ? "accepted" : "rejected");
        if (ephemeralKey.empty())
            sqlite3_bind_null(statement.get(), 2);
        else
            bindBlob(m_database, statement.get(), 2, ephemeralKey);
        bindBlob(m_database, statement.get(), 3, signature);
        if (transportType.empty()) {
            sqlite3_bind_null(statement.get(), 4);
            sqlite3_bind_null(statement.get(), 5);
        } else {
            bindText(m_database, statement.get(), 4, transportType);
            bindText(m_database, statement.get(), 5, transportDescription);
        }
        bindText(m_database, statement.get(), 6, sessionId);
        bindText(m_database, statement.get(), 7, device.id);
        sqlite3_bind_int64(statement.get(), 8, now());
        done(m_database, statement.get());
        const bool changed = sqlite3_changes(m_database) == 1;
        if (changed && accepted)
            insertCandidates(sessionId, device.id, candidates);
        execute(m_database, "COMMIT;");
        return changed;
    } catch (...) {
        sqlite3_exec(m_database, "ROLLBACK;", nullptr, nullptr, nullptr);
        throw;
    }
}

bool DeviceStore::addCandidates(const DeviceRecord &device, const std::string_view sessionId,
                                const std::vector<AgentCandidateDescription> &candidates) {
    if (candidates.empty() || candidates.size() > 32 ||
        !std::all_of(candidates.begin(), candidates.end(), [](const auto &candidate) {
            return validCandidate(candidate);
        }))
        return false;
    std::lock_guard lock(m_mutex);
    {
        Statement session(m_database,
                          "SELECT 1 FROM agent_sessions WHERE id=? AND account_id=? AND "
                          "(controller_device_id=? OR controlled_device_id=?) AND state IN "
                          "('offered','accepted') AND expires_at>?;");
        bindText(m_database, session.get(), 1, sessionId);
        sqlite3_bind_int64(session.get(), 2, device.accountId);
        bindText(m_database, session.get(), 3, device.id);
        bindText(m_database, session.get(), 4, device.id);
        sqlite3_bind_int64(session.get(), 5, now());
        if (sqlite3_step(session.get()) != SQLITE_ROW)
            return false;
    }
    {
        Statement count(m_database, "SELECT COUNT(*) FROM agent_candidates WHERE session_id=?;");
        bindText(m_database, count.get(), 1, sessionId);
        if (sqlite3_step(count.get()) != SQLITE_ROW ||
            sqlite3_column_int64(count.get(), 0) + static_cast<std::int64_t>(candidates.size()) >
                256)
            return false;
    }
    execute(m_database, "BEGIN IMMEDIATE;");
    try {
        insertCandidates(sessionId, device.id, candidates);
        execute(m_database, "COMMIT;");
        return true;
    } catch (...) {
        sqlite3_exec(m_database, "ROLLBACK;", nullptr, nullptr, nullptr);
        throw;
    }
}

bool DeviceStore::cancelSession(const DeviceRecord &device, const std::string_view sessionId) {
    std::lock_guard lock(m_mutex);
    Statement statement(
        m_database, "UPDATE agent_sessions SET state='cancelled' WHERE id=? AND "
                    "controller_device_id=? AND state IN ('offered','accepted') AND expires_at>?;");
    bindText(m_database, statement.get(), 1, sessionId);
    bindText(m_database, statement.get(), 2, device.id);
    sqlite3_bind_int64(statement.get(), 3, now());
    done(m_database, statement.get());
    return sqlite3_changes(m_database) == 1;
}

bool DeviceStore::validDisplayName(const std::string_view value) noexcept {
    return !value.empty() && value.size() <= 128 &&
           std::none_of(value.begin(), value.end(), [](const unsigned char character) {
               return character < 0x20 || character == 0x7f;
           });
}

bool DeviceStore::validPlatform(const std::string_view value) noexcept {
    return !value.empty() && value.size() <= 32 &&
           std::all_of(value.begin(), value.end(), [](const unsigned char character) {
               return (character >= 'a' && character <= 'z') ||
                      (character >= '0' && character <= '9') || character == '-' ||
                      character == '_';
           });
}

bool DeviceStore::validCandidate(const std::string_view value) noexcept {
    return !value.empty() && value.size() <= 1024 && value.find('\0') == std::string_view::npos &&
           value.find('\r') == std::string_view::npos && value.find('\n') == std::string_view::npos;
}

bool DeviceStore::validCandidate(const AgentCandidateDescription &value) noexcept {
    return validCandidate(std::string_view(value.value)) && !value.mid.empty() &&
           value.mid.size() <= 64 &&
           value.mid.find('\0') == std::string::npos && value.mid.find('\r') == std::string::npos &&
           value.mid.find('\n') == std::string::npos;
}

bool DeviceStore::validTransportDescription(const std::string_view type,
                                            const std::string_view value) noexcept {
    return (type == "offer" || type == "answer") && !value.empty() && value.size() <= 64 * 1024 &&
           value.find('\0') == std::string_view::npos;
}

std::int64_t DeviceStore::now() const {
    return m_clock();
}

std::string_view agentSessionStateName(const AgentSessionState state) noexcept {
    switch (state) {
    case AgentSessionState::Offered:
        return "offered";
    case AgentSessionState::Accepted:
        return "accepted";
    case AgentSessionState::Rejected:
        return "rejected";
    case AgentSessionState::Cancelled:
        return "cancelled";
    }
    return "cancelled";
}

} // namespace remote::server
