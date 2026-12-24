#include "remote/server/CredentialHasher.h"

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string>

namespace remote::server {
namespace {

std::runtime_error cryptoError(std::string_view operation) {
    std::array<char, 256> buffer{};
    const unsigned long code = ERR_get_error();
    if (code != 0)
        ERR_error_string_n(code, buffer.data(), buffer.size());
    return std::runtime_error(std::string(operation) + (code ? ": " + std::string(buffer.data())
                                                             : ": cryptographic operation failed"));
}

} // namespace

CredentialHasher::CredentialHasher(const std::uint64_t cost, const std::uint64_t blockSize,
                                   const std::uint64_t parallelism)
    : m_cost(cost), m_blockSize(blockSize), m_parallelism(parallelism) {
    if (cost < 2 || (cost & (cost - 1)) != 0 || blockSize == 0 || parallelism == 0)
        throw std::invalid_argument("Invalid scrypt parameters");
}

PasswordDigest CredentialHasher::hash(const std::string_view password) const {
    validatePassword(password);
    PasswordDigest result;
    result.salt.resize(16);
    if (RAND_bytes(result.salt.data(), static_cast<int>(result.salt.size())) != 1)
        throw cryptoError("Unable to generate password salt");
    result.digest = derive(password, result.salt, m_cost, m_blockSize, m_parallelism);
    result.cost = m_cost;
    result.blockSize = m_blockSize;
    result.parallelism = m_parallelism;
    return result;
}

bool CredentialHasher::verify(const std::string_view password, const PasswordDigest &stored) const {
    if (stored.salt.empty() || stored.digest.empty())
        return false;
    const auto candidate =
        derive(password, stored.salt, stored.cost, stored.blockSize, stored.parallelism);
    return candidate.size() == stored.digest.size() &&
           CRYPTO_memcmp(candidate.data(), stored.digest.data(), candidate.size()) == 0;
}

void CredentialHasher::validatePassword(const std::string_view password) {
    if (password.size() < 11)
        throw std::invalid_argument("PlaDesk owner password must contain at least 11 bytes");
    if (password.size() > 1'024)
        throw std::invalid_argument("PlaDesk owner password is too long");
}

void CredentialHasher::clear(std::string &secret) noexcept {
    if (!secret.empty())
        OPENSSL_cleanse(secret.data(), secret.size());
    secret.clear();
    secret.shrink_to_fit();
}

std::vector<unsigned char> CredentialHasher::derive(const std::string_view password,
                                                    const std::span<const unsigned char> salt,
                                                    const std::uint64_t cost,
                                                    const std::uint64_t blockSize,
                                                    const std::uint64_t parallelism) {
    if (cost < 2 || (cost & (cost - 1)) != 0 || blockSize == 0 || parallelism == 0)
        throw std::invalid_argument("Stored password parameters are invalid");

    std::vector<unsigned char> output(32);
    constexpr std::uint64_t maximumMemory = 256ULL * 1024ULL * 1024ULL;
    if (EVP_PBE_scrypt(password.data(), password.size(), salt.data(), salt.size(), cost, blockSize,
                       parallelism, maximumMemory, output.data(), output.size()) != 1) {
        throw cryptoError("Unable to derive password hash");
    }
    return output;
}

} // namespace remote::server
