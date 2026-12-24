#include "remote/server/AccountStore.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <sqlite3.h>

#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <system_error>
#include <vector>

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

void checkDone(sqlite3 *database, sqlite3_stmt *statement) {
    if (sqlite3_step(statement) != SQLITE_DONE)
        throw std::runtime_error(sqlite3_errmsg(database));
}

bool tableExists(sqlite3 *database, const char *name) {
    Statement statement(database, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?;");
    if (sqlite3_bind_text(statement.get(), 1, name, -1, SQLITE_STATIC) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(database));
    return sqlite3_step(statement.get()) == SQLITE_ROW;
}

void bindText(sqlite3 *database, sqlite3_stmt *statement, const int index,
              const std::string_view text) {
    if (sqlite3_bind_text(statement, index, text.data(), static_cast<int>(text.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(database));
    }
}

void bindBlob(sqlite3 *database, sqlite3_stmt *statement, const int index,
              const std::span<const unsigned char> bytes) {
    if (sqlite3_bind_blob(statement, index, bytes.data(), static_cast<int>(bytes.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(database));
    }
}

std::vector<unsigned char> columnBlob(sqlite3_stmt *statement, const int column) {
    const auto *data = static_cast<const unsigned char *>(sqlite3_column_blob(statement, column));
    const int size = sqlite3_column_bytes(statement, column);
    if (!data || size <= 0)
        return {};
    return {data, data + size};
}

std::int64_t unixTime(const std::chrono::system_clock::time_point value) {
    return std::chrono::duration_cast<std::chrono::seconds>(value.time_since_epoch()).count();
}

std::array<unsigned char, SHA256_DIGEST_LENGTH> tokenHash(const std::string_view token) {
    std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
    SHA256(reinterpret_cast<const unsigned char *>(token.data()), token.size(), digest.data());
    return digest;
}

std::string base64Url(const std::span<const unsigned char> bytes) {
    std::string encoded(4 * ((bytes.size() + 2) / 3), '\0');
    const int size = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(encoded.data()),
                                     bytes.data(), static_cast<int>(bytes.size()));
    if (size <= 0)
        throw std::runtime_error("Unable to encode session token");
    encoded.resize(static_cast<std::size_t>(size));
    for (char &character : encoded) {
        if (character == '+')
            character = '-';
        else if (character == '/')
            character = '_';
    }
    while (!encoded.empty() && encoded.back() == '=')
        encoded.pop_back();
    return encoded;
}

} // namespace

AccountStore::AccountStore(const std::filesystem::path &databasePath, CredentialHasher hasher)
    : m_hasher(std::move(hasher)) {
    std::filesystem::create_directories(databasePath.parent_path());
    std::filesystem::permissions(databasePath.parent_path(), std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    if (sqlite3_open_v2(databasePath.c_str(), &m_database,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        const std::string detail = m_database ? sqlite3_errmsg(m_database) : "unknown SQLite error";
        if (m_database)
            sqlite3_close(m_database);
        m_database = nullptr;
        throw std::runtime_error("Unable to open account database: " + detail);
    }
    std::filesystem::permissions(
        databasePath, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);
    sqlite3_busy_timeout(m_database, 5'000);
    initializeSchema();
}

AccountStore::~AccountStore() {
    if (m_database)
        sqlite3_close(m_database);
}

void AccountStore::initializeSchema() {
    execute(m_database, "PRAGMA journal_mode=WAL;");
    execute(m_database, "PRAGMA foreign_keys=ON;");
    execute(m_database, "CREATE TABLE IF NOT EXISTS accounts ("
                        "id INTEGER PRIMARY KEY CHECK(id = 1),"
                        "username TEXT NOT NULL UNIQUE,"
                        "password_salt BLOB NOT NULL,"
                        "password_hash BLOB NOT NULL,"
                        "scrypt_cost INTEGER NOT NULL,"
                        "scrypt_block_size INTEGER NOT NULL,"
                        "scrypt_parallelism INTEGER NOT NULL,"
                        "auth_generation INTEGER NOT NULL DEFAULT 1,"
                        "created_at INTEGER NOT NULL"
                        ");");
    execute(m_database, "CREATE TABLE IF NOT EXISTS sessions ("
                        "token_hash BLOB PRIMARY KEY,"
                        "account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,"
                        "auth_generation INTEGER NOT NULL,"
                        "expires_at INTEGER NOT NULL"
                        ");");
    execute(m_database, "CREATE INDEX IF NOT EXISTS sessions_expiry ON sessions(expires_at);");
}

bool AccountStore::ownerExists() const {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database, "SELECT 1 FROM accounts WHERE id = 1;");
    return sqlite3_step(statement.get()) == SQLITE_ROW;
}

void AccountStore::createOwner(const std::string_view username, const std::string_view password) {
    if (!validUsername(username))
        throw std::invalid_argument(
            "Username must contain 3-64 ASCII letters, digits, '.', '_' or '-'");
    const PasswordDigest digest = m_hasher.hash(password);

    std::lock_guard lock(m_mutex);
    Statement statement(
        m_database, "INSERT INTO accounts(id, username, password_salt, password_hash, scrypt_cost, "
                    "scrypt_block_size, scrypt_parallelism, auth_generation, created_at) "
                    "VALUES(1, ?, ?, ?, ?, ?, ?, 1, ?);");
    bindText(m_database, statement.get(), 1, username);
    bindBlob(m_database, statement.get(), 2, digest.salt);
    bindBlob(m_database, statement.get(), 3, digest.digest);
    sqlite3_bind_int64(statement.get(), 4, static_cast<sqlite3_int64>(digest.cost));
    sqlite3_bind_int64(statement.get(), 5, static_cast<sqlite3_int64>(digest.blockSize));
    sqlite3_bind_int64(statement.get(), 6, static_cast<sqlite3_int64>(digest.parallelism));
    sqlite3_bind_int64(statement.get(), 7, unixTime(std::chrono::system_clock::now()));
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
        if (sqlite3_extended_errcode(m_database) == SQLITE_CONSTRAINT_PRIMARYKEY ||
            sqlite3_extended_errcode(m_database) == SQLITE_CONSTRAINT_UNIQUE) {
            throw std::runtime_error("PlaDesk owner account already exists");
        }
        throw std::runtime_error(sqlite3_errmsg(m_database));
    }
}

void AccountStore::resetOwnerPassword(const std::string_view password) {
    const PasswordDigest digest = m_hasher.hash(password);
    std::lock_guard lock(m_mutex);
    execute(m_database, "BEGIN IMMEDIATE;");
    try {
        Statement update(m_database,
                         "UPDATE accounts SET password_salt=?, password_hash=?, scrypt_cost=?, "
                         "scrypt_block_size=?, scrypt_parallelism=?, "
                         "auth_generation=auth_generation+1 WHERE id=1;");
        bindBlob(m_database, update.get(), 1, digest.salt);
        bindBlob(m_database, update.get(), 2, digest.digest);
        sqlite3_bind_int64(update.get(), 3, static_cast<sqlite3_int64>(digest.cost));
        sqlite3_bind_int64(update.get(), 4, static_cast<sqlite3_int64>(digest.blockSize));
        sqlite3_bind_int64(update.get(), 5, static_cast<sqlite3_int64>(digest.parallelism));
        checkDone(m_database, update.get());
        if (sqlite3_changes(m_database) != 1)
            throw std::runtime_error("PlaDesk owner account has not been initialized");
        execute(m_database, "DELETE FROM sessions;");
        if (tableExists(m_database, "agent_sessions")) {
            execute(m_database, "UPDATE agent_sessions SET state='cancelled' "
                                "WHERE state IN ('offered','accepted');");
        }
        execute(m_database, "COMMIT;");
    } catch (...) {
        sqlite3_exec(m_database, "ROLLBACK;", nullptr, nullptr, nullptr);
        throw;
    }
}

std::optional<AccountIdentity> AccountStore::authenticate(const std::string_view username,
                                                          const std::string_view password) const {
    std::lock_guard lock(m_mutex);
    Statement statement(m_database,
                        "SELECT id, username, password_salt, password_hash, scrypt_cost, "
                        "scrypt_block_size, scrypt_parallelism, auth_generation "
                        "FROM accounts WHERE id=1;");
    if (sqlite3_step(statement.get()) != SQLITE_ROW)
        return std::nullopt;

    const char *storedUsername =
        reinterpret_cast<const char *>(sqlite3_column_text(statement.get(), 1));
    PasswordDigest digest;
    digest.salt = columnBlob(statement.get(), 2);
    digest.digest = columnBlob(statement.get(), 3);
    digest.cost = static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 4));
    digest.blockSize = static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 5));
    digest.parallelism = static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 6));

    const bool usernameMatches = storedUsername && username == storedUsername;
    const bool passwordMatches = m_hasher.verify(password, digest);
    if (!usernameMatches || !passwordMatches)
        return std::nullopt;

    return AccountIdentity{sqlite3_column_int64(statement.get(), 0), storedUsername,
                           static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 7))};
}

std::string AccountStore::createSession(const AccountIdentity &account,
                                        const std::chrono::seconds lifetime) {
    if (lifetime <= std::chrono::seconds::zero() || lifetime > std::chrono::hours(24 * 31))
        throw std::invalid_argument("Invalid session lifetime");
    std::array<unsigned char, 32> randomToken{};
    if (RAND_bytes(randomToken.data(), static_cast<int>(randomToken.size())) != 1)
        throw std::runtime_error("Unable to generate session token");
    std::string token = base64Url(randomToken);
    const auto hash = tokenHash(token);

    std::lock_guard lock(m_mutex);
    execute(m_database, "DELETE FROM sessions WHERE expires_at <= unixepoch();");
    Statement statement(m_database,
                        "INSERT INTO sessions(token_hash, account_id, auth_generation, expires_at) "
                        "VALUES(?, ?, ?, ?);");
    bindBlob(m_database, statement.get(), 1, hash);
    sqlite3_bind_int64(statement.get(), 2, account.id);
    sqlite3_bind_int64(statement.get(), 3, static_cast<sqlite3_int64>(account.authGeneration));
    sqlite3_bind_int64(statement.get(), 4, unixTime(std::chrono::system_clock::now() + lifetime));
    checkDone(m_database, statement.get());
    return token;
}

std::optional<AccountIdentity> AccountStore::validateSession(const std::string_view token) const {
    if (token.size() < 32 || token.size() > 128)
        return std::nullopt;
    const auto hash = tokenHash(token);
    std::lock_guard lock(m_mutex);
    Statement statement(m_database, "SELECT a.id, a.username, a.auth_generation "
                                    "FROM sessions s JOIN accounts a ON a.id=s.account_id "
                                    "WHERE s.token_hash=? AND s.expires_at>unixepoch() "
                                    "AND s.auth_generation=a.auth_generation;");
    bindBlob(m_database, statement.get(), 1, hash);
    if (sqlite3_step(statement.get()) != SQLITE_ROW)
        return std::nullopt;
    const char *username = reinterpret_cast<const char *>(sqlite3_column_text(statement.get(), 1));
    return AccountIdentity{sqlite3_column_int64(statement.get(), 0), username ? username : "",
                           static_cast<std::uint64_t>(sqlite3_column_int64(statement.get(), 2))};
}

void AccountStore::revokeSession(const std::string_view token) {
    const auto hash = tokenHash(token);
    std::lock_guard lock(m_mutex);
    Statement statement(m_database, "DELETE FROM sessions WHERE token_hash=?;");
    bindBlob(m_database, statement.get(), 1, hash);
    checkDone(m_database, statement.get());
}

void AccountStore::revokeAllSessions() {
    std::lock_guard lock(m_mutex);
    execute(m_database, "DELETE FROM sessions;");
}

bool AccountStore::validUsername(const std::string_view username) noexcept {
    if (username.size() < 3 || username.size() > 64)
        return false;
    return std::all_of(username.cbegin(), username.cend(), [](const unsigned char character) {
        return std::isalnum(character) != 0 || character == '.' || character == '_' ||
               character == '-';
    });
}

} // namespace remote::server
