#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace remote::server {

class ServerIdentity {
  public:
    [[nodiscard]] static ServerIdentity loadOrCreate(const std::filesystem::path &privateKeyPath);

    [[nodiscard]] const std::string &id() const noexcept {
        return m_id;
    }
    [[nodiscard]] const std::vector<unsigned char> &publicKey() const noexcept {
        return m_publicKey;
    }

  private:
    std::string m_id;
    std::vector<unsigned char> m_publicKey;
};

} // namespace remote::server
