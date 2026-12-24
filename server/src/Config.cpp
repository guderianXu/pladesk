#include "remote/server/Config.h"

#include <charconv>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace remote::server {
namespace {

std::string environment(const char *name, std::string fallback) {
    const char *value = std::getenv(name);
    return value && *value ? value : std::move(fallback);
}

std::uint64_t positiveInteger(const char *name, const std::uint64_t fallback,
                              const std::uint64_t maximum) {
    const char *raw = std::getenv(name);
    if (!raw || !*raw)
        return fallback;

    std::uint64_t value = 0;
    const std::string_view text(raw);
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value == 0 || value > maximum) {
        throw std::runtime_error(std::string("Invalid ") + name);
    }
    return value;
}

} // namespace

Config Config::fromEnvironment() {
    Config config;
    config.bindAddress = environment("REMOTE_SERVER_BIND", config.bindAddress);
    config.dataDirectory = environment("REMOTE_SERVER_DATA_DIR", config.dataDirectory.string());
    config.port =
        static_cast<std::uint16_t>(positiveInteger("REMOTE_SERVER_PORT", config.port, UINT16_MAX));
    const auto defaultWorkers = std::max(2U, std::thread::hardware_concurrency());
    config.workerThreads =
        static_cast<std::size_t>(positiveInteger("REMOTE_SERVER_WORKERS", defaultWorkers, 64));
    config.turnPublicHost = environment("REMOTE_TURN_PUBLIC_HOST", {});
    config.turnPort = static_cast<std::uint16_t>(
        positiveInteger("REMOTE_TURN_PORT", config.turnPort, UINT16_MAX));
    config.turnSecretFile = environment("REMOTE_TURN_SECRET_FILE", {});
    return config;
}

} // namespace remote::server
