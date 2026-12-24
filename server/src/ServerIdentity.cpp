#include "remote/server/ServerIdentity.h"

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/sha.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <unistd.h>

namespace remote::server {
namespace {

using KeyPointer = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using KeyContextPointer = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

struct FileCloser {
    void operator()(FILE *file) const noexcept {
        if (file)
            std::fclose(file);
    }
};

std::runtime_error cryptoError(std::string_view operation) {
    std::array<char, 256> buffer{};
    const unsigned long code = ERR_get_error();
    if (code != 0)
        ERR_error_string_n(code, buffer.data(), buffer.size());
    return std::runtime_error(std::string(operation) + (code ? ": " + std::string(buffer.data())
                                                             : ": cryptographic operation failed"));
}

KeyPointer loadKey(const std::filesystem::path &path) {
    std::unique_ptr<FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
    if (!file)
        throw std::system_error(errno, std::generic_category(), "Unable to open server identity");
    EVP_PKEY *raw = PEM_read_PrivateKey(file.get(), nullptr, nullptr, nullptr);
    if (!raw)
        throw cryptoError("Unable to parse server identity");
    KeyPointer key(raw, &EVP_PKEY_free);
    if (EVP_PKEY_id(key.get()) != EVP_PKEY_ED25519)
        throw std::runtime_error("Server identity is not an Ed25519 private key");
    return key;
}

KeyPointer generateKey() {
    KeyContextPointer context(EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr), &EVP_PKEY_CTX_free);
    if (!context || EVP_PKEY_keygen_init(context.get()) != 1)
        throw cryptoError("Unable to initialize server identity generation");
    EVP_PKEY *raw = nullptr;
    if (EVP_PKEY_keygen(context.get(), &raw) != 1)
        throw cryptoError("Unable to generate server identity");
    return KeyPointer(raw, &EVP_PKEY_free);
}

void writeKey(const std::filesystem::path &path, EVP_PKEY *key) {
    const auto temporary = path.string() + ".new";
    const int descriptor = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (descriptor < 0)
        throw std::system_error(errno, std::generic_category(), "Unable to create server identity");

    FILE *rawFile = ::fdopen(descriptor, "wb");
    if (!rawFile) {
        const int savedError = errno;
        ::close(descriptor);
        ::unlink(temporary.c_str());
        throw std::system_error(savedError, std::generic_category(),
                                "Unable to write server identity");
    }

    const bool written =
        PEM_write_PrivateKey(rawFile, key, nullptr, nullptr, 0, nullptr, nullptr) == 1;
    const bool flushed = std::fflush(rawFile) == 0;
    const bool synced = ::fsync(::fileno(rawFile)) == 0;
    const bool closed = std::fclose(rawFile) == 0;
    if (!written || !flushed || !synced || !closed) {
        ::unlink(temporary.c_str());
        if (!written)
            throw cryptoError("Unable to encode server identity");
        throw std::system_error(errno ? errno : EIO, std::generic_category(),
                                "Unable to commit server identity");
    }
    if (::rename(temporary.c_str(), path.c_str()) != 0) {
        const int savedError = errno;
        ::unlink(temporary.c_str());
        throw std::system_error(savedError, std::generic_category(),
                                "Unable to install server identity");
    }
}

std::string hex(std::span<const unsigned char> bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const unsigned char byte : bytes) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 0x0f]);
    }
    return result;
}

} // namespace

ServerIdentity ServerIdentity::loadOrCreate(const std::filesystem::path &privateKeyPath) {
    std::filesystem::create_directories(privateKeyPath.parent_path());
    std::filesystem::permissions(privateKeyPath.parent_path(), std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);

    KeyPointer key(nullptr, &EVP_PKEY_free);
    if (std::filesystem::exists(privateKeyPath)) {
        key = loadKey(privateKeyPath);
    } else {
        key = generateKey();
        writeKey(privateKeyPath, key.get());
    }
    std::filesystem::permissions(
        privateKeyPath, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace);

    ServerIdentity identity;
    identity.m_publicKey.resize(32);
    std::size_t publicKeySize = identity.m_publicKey.size();
    if (EVP_PKEY_get_raw_public_key(key.get(), identity.m_publicKey.data(), &publicKeySize) != 1)
        throw cryptoError("Unable to read server public key");
    identity.m_publicKey.resize(publicKeySize);

    std::array<unsigned char, SHA256_DIGEST_LENGTH> fingerprint{};
    SHA256(identity.m_publicKey.data(), identity.m_publicKey.size(), fingerprint.data());
    identity.m_id = hex(fingerprint);
    return identity;
}

} // namespace remote::server
