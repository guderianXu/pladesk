#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace remote::server {

struct Config {
    std::string bindAddress = "127.0.0.1";
    std::uint16_t port = 8080;
    std::filesystem::path dataDirectory = "./data";
    std::size_t workerThreads = 2;
    std::string turnPublicHost;
    std::uint16_t turnPort = 3478;
    std::filesystem::path turnSecretFile;

    [[nodiscard]] static Config fromEnvironment();
};

} // namespace remote::server
