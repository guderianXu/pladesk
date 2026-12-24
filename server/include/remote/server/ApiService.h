#pragma once

#include "remote/server/AccountStore.h"
#include "remote/server/DeviceStore.h"
#include "remote/server/ServerIdentity.h"
#include "remote/server/TurnCredentialService.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace remote::server {

struct ApiRequest {
    std::string method;
    std::string target;
    std::string body;
    std::string authorization;
    std::string remoteAddress;
};

struct ApiResponse {
    unsigned status = 500;
    std::string body;
    bool noStore = true;
};

class ApiService {
  public:
    ApiService(AccountStore &accounts, DeviceStore &devices, ServerIdentity identity,
               TurnCredentialService *turn = nullptr,
               std::filesystem::path setupSecretFile = {});

    [[nodiscard]] ApiResponse handle(ApiRequest request);

  private:
    struct LoginAttempt {
        unsigned failures = 0;
        std::chrono::steady_clock::time_point windowStarted{};
        std::chrono::steady_clock::time_point blockedUntil{};
    };

    [[nodiscard]] bool loginBlocked(std::string_view key,
                                    std::chrono::steady_clock::time_point now);
    void recordLoginFailure(std::string_view key, std::chrono::steady_clock::time_point now);
    void clearLoginFailures(std::string_view key);
    [[nodiscard]] static std::string bearerToken(std::string_view authorization);
    [[nodiscard]] static std::string deviceToken(std::string_view authorization);
    [[nodiscard]] static ApiResponse json(unsigned status, std::string body);

    AccountStore &m_accounts;
    DeviceStore &m_devices;
    ServerIdentity m_identity;
    TurnCredentialService *m_turn = nullptr;
    std::filesystem::path m_setupSecretFile;
    std::mutex m_setupMutex;
    std::mutex m_attemptMutex;
    std::unordered_map<std::string, LoginAttempt> m_loginAttempts;
};

} // namespace remote::server
