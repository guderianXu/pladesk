#pragma once

#include "remote/server/CredentialHasher.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

struct sqlite3;

namespace remote::server {

struct AccountIdentity {
    std::int64_t id = 0;
    std::string username;
    std::uint64_t authGeneration = 0;
};

class AccountStore {
  public:
    explicit AccountStore(const std::filesystem::path &databasePath,
                          CredentialHasher hasher = CredentialHasher());
    ~AccountStore();

    AccountStore(const AccountStore &) = delete;
    AccountStore &operator=(const AccountStore &) = delete;

    [[nodiscard]] bool ownerExists() const;
    void createOwner(std::string_view username, std::string_view password);
    void resetOwnerPassword(std::string_view password);
    [[nodiscard]] std::optional<AccountIdentity> authenticate(std::string_view username,
                                                              std::string_view password) const;

    [[nodiscard]] std::string createSession(const AccountIdentity &account,
                                            std::chrono::seconds lifetime);
    [[nodiscard]] std::optional<AccountIdentity> validateSession(std::string_view token) const;
    void revokeSession(std::string_view token);
    void revokeAllSessions();

    [[nodiscard]] static bool validUsername(std::string_view username) noexcept;

  private:
    void initializeSchema();

    sqlite3 *m_database = nullptr;
    CredentialHasher m_hasher;
    mutable std::mutex m_mutex;
};

} // namespace remote::server
