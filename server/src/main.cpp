#include "remote/server/AccountStore.h"
#include "remote/server/ApiService.h"
#include "remote/server/Config.h"
#include "remote/server/CredentialHasher.h"
#include "remote/server/DeviceStore.h"
#include "remote/server/HttpServer.h"
#include "remote/server/ServerIdentity.h"
#include "remote/server/TurnCredentialService.h"

#include <termios.h>
#include <unistd.h>

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

class TerminalEchoGuard {
  public:
    TerminalEchoGuard() {
        if (::isatty(STDIN_FILENO) == 0)
            return;
        if (::tcgetattr(STDIN_FILENO, &m_original) != 0)
            throw std::runtime_error("Unable to read terminal settings");
        termios hidden = m_original;
        hidden.c_lflag &= static_cast<tcflag_t>(~ECHO);
        if (::tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden) != 0)
            throw std::runtime_error("Unable to hide terminal input");
        m_active = true;
    }

    ~TerminalEchoGuard() {
        if (m_active)
            ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &m_original);
    }

  private:
    termios m_original{};
    bool m_active = false;
};

std::string readSecret(std::string_view prompt) {
    std::cerr << prompt << std::flush;
    TerminalEchoGuard guard;
    std::string secret;
    if (!std::getline(std::cin, secret))
        throw std::runtime_error("Unable to read password");
    std::cerr << '\n';
    return secret;
}

std::string confirmedPassword() {
    std::string first = readSecret("New PlaDesk owner password: ");
    std::string second = readSecret("Confirm PlaDesk owner password: ");
    if (first != second) {
        remote::server::CredentialHasher::clear(first);
        remote::server::CredentialHasher::clear(second);
        throw std::runtime_error("Passwords do not match");
    }
    remote::server::CredentialHasher::clear(second);
    return first;
}

std::optional<std::string> option(int argc, char **argv, std::string_view name) {
    for (int index = 2; index + 1 < argc; ++index) {
        if (argv[index] == name)
            return argv[index + 1];
    }
    return std::nullopt;
}

std::string readTrimmedFile(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Unable to read TURN secret file: " + path.string());
    std::string value((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ' ||
                              value.back() == '\t'))
        value.pop_back();
    if (value.size() < 32)
        throw std::runtime_error("TURN shared secret must contain at least 32 bytes");
    if (value.size() > 4'096)
        throw std::runtime_error("TURN shared secret file is unexpectedly large");
    return value;
}

void usage() {
    std::cerr << "Usage:\n"
                 "  pladesk-server serve\n"
                 "  pladesk-server init-owner --username <name>\n"
                 "  pladesk-server has-owner\n"
                 "  pladesk-server reset-password\n"
                 "  pladesk-server server-info\n";
}

} // namespace

int main(int argc, char **argv) {
    try {
        const remote::server::Config config = remote::server::Config::fromEnvironment();
        std::filesystem::create_directories(config.dataDirectory);
        const auto databasePath = config.dataDirectory / "remote-server.sqlite3";
        const auto identityPath = config.dataDirectory / "server-identity.pem";
        const std::string command = argc >= 2 ? argv[1] : "serve";

        if (command == "init-owner") {
            const auto username = option(argc, argv, "--username");
            if (!username) {
                usage();
                return 2;
            }
            remote::server::AccountStore accounts(databasePath);
            std::string password = confirmedPassword();
            try {
                accounts.createOwner(*username, password);
            } catch (...) {
                remote::server::CredentialHasher::clear(password);
                throw;
            }
            remote::server::CredentialHasher::clear(password);
            const auto identity = remote::server::ServerIdentity::loadOrCreate(identityPath);
            std::cout << "PlaDesk owner initialized.\nServer ID: " << identity.id() << '\n';
            return 0;
        }

        if (command == "reset-password") {
            remote::server::AccountStore accounts(databasePath);
            std::string password = confirmedPassword();
            try {
                accounts.resetOwnerPassword(password);
            } catch (...) {
                remote::server::CredentialHasher::clear(password);
                throw;
            }
            remote::server::CredentialHasher::clear(password);
            std::cout << "PlaDesk owner password reset; login and active Agent sessions were "
                         "revoked.\n";
            return 0;
        }

        if (command == "has-owner") {
            remote::server::AccountStore accounts(databasePath);
            return accounts.ownerExists() ? 0 : 3;
        }

        if (command == "server-info") {
            const auto identity = remote::server::ServerIdentity::loadOrCreate(identityPath);
            std::cout << "Server ID: " << identity.id() << '\n';
            return 0;
        }

        if (command != "serve") {
            usage();
            return 2;
        }

        remote::server::AccountStore accounts(databasePath);
        const auto setupSecretPath = config.dataDirectory / "owner-setup-code";
        if (!accounts.ownerExists() && !std::filesystem::is_regular_file(setupSecretPath))
            throw std::runtime_error(
                "Owner account is not initialized; run init-owner or create owner-setup-code first");
        remote::server::DeviceStore devices(databasePath);
        auto identity = remote::server::ServerIdentity::loadOrCreate(identityPath);
        std::cout << "Server ID: " << identity.id() << '\n';
        std::unique_ptr<remote::server::TurnCredentialService> turn;
        if (!config.turnPublicHost.empty() || !config.turnSecretFile.empty()) {
            if (config.turnPublicHost.empty() || config.turnSecretFile.empty())
                throw std::runtime_error(
                    "REMOTE_TURN_PUBLIC_HOST and REMOTE_TURN_SECRET_FILE must be set together");
            turn = std::make_unique<remote::server::TurnCredentialService>(
                config.turnPublicHost, config.turnPort, readTrimmedFile(config.turnSecretFile));
        }
        remote::server::ApiService api(accounts, devices, std::move(identity), turn.get(),
                                       setupSecretPath);
        remote::server::HttpServer server(config, api);
        return server.run();
    } catch (const std::exception &exception) {
        std::cerr << "pladesk-server: " << exception.what() << '\n';
        return 1;
    }
}
