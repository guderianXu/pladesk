#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace remote::server {

struct PasswordDigest {
    std::vector<unsigned char> salt;
    std::vector<unsigned char> digest;
    std::uint64_t cost = 0;
    std::uint64_t blockSize = 0;
    std::uint64_t parallelism = 0;
};

class CredentialHasher {
  public:
    explicit CredentialHasher(std::uint64_t cost = 65'536, std::uint64_t blockSize = 8,
                              std::uint64_t parallelism = 1);

    [[nodiscard]] PasswordDigest hash(std::string_view password) const;
    [[nodiscard]] bool verify(std::string_view password, const PasswordDigest &stored) const;

    static void validatePassword(std::string_view password);
    static void clear(std::string &secret) noexcept;

  private:
    [[nodiscard]] static std::vector<unsigned char>
    derive(std::string_view password, std::span<const unsigned char> salt, std::uint64_t cost,
           std::uint64_t blockSize, std::uint64_t parallelism);

    std::uint64_t m_cost;
    std::uint64_t m_blockSize;
    std::uint64_t m_parallelism;
};

} // namespace remote::server
