#include "remote/server/TurnCredentialService.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <chrono>
#include <stdexcept>
#include <utility>

namespace remote::server {

TurnCredentialService::TurnCredentialService(std::string publicHost, const std::uint16_t port,
                                             std::string sharedSecret, Clock clock)
    : m_publicHost(std::move(publicHost)), m_port(port), m_sharedSecret(std::move(sharedSecret)),
      m_clock(std::move(clock)) {
    if (!m_clock) {
        m_clock = [] {
            return std::chrono::duration_cast<std::chrono::seconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                .count();
        };
    }
}

TurnCredentialService::~TurnCredentialService() {
    if (!m_sharedSecret.empty())
        OPENSSL_cleanse(m_sharedSecret.data(), m_sharedSecret.size());
}

bool TurnCredentialService::available() const noexcept {
    return !m_publicHost.empty() && !m_sharedSecret.empty() && m_port != 0;
}

TurnCredentials TurnCredentialService::issue(const DeviceRecord &device) const {
    if (!available() || device.id.size() != 32)
        throw std::logic_error("TURN credentials are not configured");

    TurnCredentials result;
    result.expiresAt = m_clock() + CredentialLifetimeSeconds;
    result.ttlSeconds = CredentialLifetimeSeconds;
    result.username = std::to_string(result.expiresAt) + ":" + device.id;

    unsigned int digestSize = 0;
    unsigned char digest[EVP_MAX_MD_SIZE]{};
    if (!HMAC(EVP_sha1(), m_sharedSecret.data(), static_cast<int>(m_sharedSecret.size()),
              reinterpret_cast<const unsigned char *>(result.username.data()),
              result.username.size(), digest, &digestSize))
        throw std::runtime_error("Unable to issue TURN credentials");

    result.credential.resize(4 * ((digestSize + 2) / 3));
    const int encoded = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(result.credential.data()),
                                        digest, static_cast<int>(digestSize));
    OPENSSL_cleanse(digest, sizeof(digest));
    if (encoded <= 0)
        throw std::runtime_error("Unable to encode TURN credentials");
    result.credential.resize(static_cast<std::size_t>(encoded));

    const std::string endpoint = m_publicHost + ":" + std::to_string(m_port);
    result.urls = {"stun:" + endpoint, "turn:" + endpoint + "?transport=udp",
                   "turn:" + endpoint + "?transport=tcp"};
    return result;
}

} // namespace remote::server
