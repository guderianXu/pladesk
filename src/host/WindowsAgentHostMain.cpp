#include "agent/AgentAccountController.h"
#include "agent/AgentFileTransferController.h"
#include "config/ServerConfiguration.h"
#include "agent/AgentApiClient.h"
#include "agent/AgentRemoteRuntime.h"
#include "agent/AgentSessionController.h"
#include "host/WindowsHostIpc.h"
#include "host/WindowsHostPresence.h"
#include "host/WindowsSecureDesktopClient.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMetaObject>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <shellapi.h>
#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cwchar>
#include <optional>
#include <string_view>
#include <thread>

namespace {

struct LaunchArguments {
    std::uint32_t serviceProcessId = 0;
    std::uint32_t sessionId = 0;
    std::optional<std::array<std::uint8_t, 32>> nonce;
    std::optional<std::array<std::uint8_t, 32>> bridgeNonce;
};

bool parseUnsigned(const std::wstring_view text, std::uint32_t *value) {
    if (text.empty() || !value)
        return false;
    std::uint64_t parsed = 0;
    for (const wchar_t character : text) {
        if (character < L'0' || character > L'9')
            return false;
        parsed = parsed * 10U + static_cast<std::uint64_t>(character - L'0');
        if (parsed > UINT32_MAX)
            return false;
    }
    *value = static_cast<std::uint32_t>(parsed);
    return true;
}

std::optional<std::array<std::uint8_t, 32>> parseNonce(const std::wstring_view value) {
    if (value.size() != 64)
        return std::nullopt;
    std::array<std::uint8_t, 32> nonce{};
    const auto nibble = [](const wchar_t character) -> int {
        if (character >= L'0' && character <= L'9')
            return character - L'0';
        if (character >= L'a' && character <= L'f')
            return character - L'a' + 10;
        if (character >= L'A' && character <= L'F')
            return character - L'A' + 10;
        return -1;
    };
    for (std::size_t index = 0; index < nonce.size(); ++index) {
        const int high = nibble(value[index * 2]);
        const int low = nibble(value[index * 2 + 1]);
        if (high < 0 || low < 0)
            return std::nullopt;
        nonce[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return nonce;
}

std::optional<LaunchArguments> parseArguments(const int argc, wchar_t *argv[]) {
    LaunchArguments parsed;
    bool defaultDesktop = false;
    for (int index = 1; index < argc; index += 2) {
        if (index + 1 >= argc)
            return std::nullopt;
        const std::wstring_view option(argv[index]);
        const std::wstring_view value(argv[index + 1]);
        if (option == L"--service-pid") {
            if (!parseUnsigned(value, &parsed.serviceProcessId))
                return std::nullopt;
        } else if (option == L"--session-id") {
            if (!parseUnsigned(value, &parsed.sessionId))
                return std::nullopt;
        } else if (option == L"--nonce") {
            parsed.nonce = parseNonce(value);
            if (!parsed.nonce)
                return std::nullopt;
        } else if (option == L"--bridge-nonce") {
            parsed.bridgeNonce = parseNonce(value);
            if (!parsed.bridgeNonce)
                return std::nullopt;
        } else if (option == L"--desktop") {
            defaultDesktop = value == L"default";
            if (!defaultDesktop)
                return std::nullopt;
        } else {
            return std::nullopt;
        }
    }
    if (parsed.serviceProcessId == 0 || parsed.sessionId == 0 || !parsed.nonce ||
        !parsed.bridgeNonce || !defaultDesktop)
        return std::nullopt;
    return parsed;
}

bool isExpectedSessionAndDesktop(const std::uint32_t sessionId) {
    DWORD actualSessionId = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &actualSessionId) ||
        actualSessionId != sessionId)
        return false;
    std::array<wchar_t, 64> desktop{};
    DWORD desktopBytes = 0;
    return GetUserObjectInformationW(
               GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop.data(),
               static_cast<DWORD>(desktop.size() * sizeof(wchar_t)), &desktopBytes) != FALSE &&
           _wcsicmp(desktop.data(), L"Default") == 0;
}

int runAgentHost(const LaunchArguments &arguments) {
    if (!isExpectedSessionAndDesktop(arguments.sessionId))
        return ERROR_ACCESS_DENIED;

    // Do not open the LocalSystem service process from this ordinary-user host.
    // A service process normally has a DACL that rejects OpenProcess even for
    // SYNCHRONIZE, which used to make the Agent Host exit before it could create
    // host.log. The authenticated named pipe below already binds the child PID,
    // parent PID, WTS session, user SID, process creation time and nonce. The
    // pipe also remains the lifetime signal used by the watcher thread.

    remote::host::WindowsAgentHostPresence presence;

    const remote::host::WindowsHostHello hello{remote::host::WindowsHostRole::SessionHost,
                                               GetCurrentProcessId(), arguments.sessionId,
                                               arguments.serviceProcessId, *arguments.nonce};
    remote::host::WindowsHostClientConnection serviceConnection;
    const auto authenticated = serviceConnection.connectAndAuthenticate(hello);
    if (authenticated != remote::host::WindowsHostIpcError::None)
        return ERROR_ACCESS_DENIED;
    remote::host::WindowsSecureDesktopClient::instance().configure(*arguments.bridgeNonce);

    QByteArray executableName("remote-agent-host");
    char *qtArguments[] = {executableName.data(), nullptr};
    int qtArgumentCount = 1;
    QGuiApplication application(qtArgumentCount, qtArguments);
    QCoreApplication::setOrganizationName(QStringLiteral("Remote"));
    QCoreApplication::setApplicationName(QStringLiteral("Remote"));

    const QString logDirectory =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(logDirectory);
    QFile logFile(logDirectory + QStringLiteral("/host.log"));
    static_cast<void>(logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text));
    const auto log = [&logFile](const QString &message) {
        if (!logFile.isOpen())
            return;
        QTextStream stream(&logFile);
        stream << QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) << ' ' << message
               << '\n';
        logFile.flush();
    };
    log(QStringLiteral("Agent Host started in WTS session %1.").arg(arguments.sessionId));

    remote::agent::AgentApiClient api;
    remote::config::ServerConfiguration serverConfiguration;
    QString trustError;
    if (!remote::config::ServerConfigurationLoader::load(&serverConfiguration, &trustError) ||
        !api.setEndpoint(serverConfiguration.origin, &trustError) ||
        !api.setTrustedCaCertificate(serverConfiguration.caCertificatePem, &trustError)) {
        serverConfiguration.caCertificatePem.fill('\0');
        log(QStringLiteral("Server trust configuration failed: ") + trustError);
        serviceConnection.close();
        return ERROR_INVALID_DATA;
    }
    serverConfiguration.caCertificatePem.fill('\0');
    QSettings accountSettings;
    if (!serverConfiguration.expectedServerId.isEmpty())
        accountSettings.setValue(QStringLiteral("agent/account/serverId"),
                                 serverConfiguration.expectedServerId);
    remote::agent::AgentAccountController account(&api, nullptr, &accountSettings);
    account.setPersistentDeviceHost(true);
    remote::agent::AgentSessionController sessions(&account);
    sessions.setAllowRemoteAccess(true);
    remote::agent::AgentRemoteRuntime runtime(&sessions);
    remote::agent::AgentFileTransferController fileTransfers(&sessions);
    bool filePromptVisible = false;
    QObject::connect(&fileTransfers, &remote::agent::AgentFileTransferController::stateChanged,
                     &application, [&] {
        if (fileTransfers.state() !=
                remote::agent::AgentFileTransferController::IncomingOffer ||
            filePromptVisible)
            return;
        filePromptVisible = true;
        QTimer::singleShot(0, &application, [&] {
            if (fileTransfers.state() !=
                remote::agent::AgentFileTransferController::IncomingOffer) {
                filePromptVisible = false;
                return;
            }
            const QString prompt =
                QStringLiteral("当前远程连接希望发送文件：\n\n%1\n%2 字节\n\n"
                               "是否接收并保存到当前用户的“下载”目录？")
                    .arg(fileTransfers.fileName())
                    .arg(fileTransfers.totalBytes());
            const std::wstring promptText = prompt.toStdWString();
            const int response = MessageBoxW(
                nullptr, promptText.c_str(), L"Remote 文件传输",
                MB_YESNO | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND);
            if (response == IDYES) {
                if (!fileTransfers.acceptIncomingToDownloads()) {
                    const std::wstring error = fileTransfers.errorMessage().toStdWString();
                    MessageBoxW(nullptr, error.c_str(), L"Remote 文件传输失败",
                                MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
                }
            } else {
                fileTransfers.rejectIncoming();
            }
            filePromptVisible = false;
        });
    });
    const auto claimIncomingOwnership = [&] {
        if (!account.localEnrolled()) {
            log(QStringLiteral("Saved device identity is not available yet."));
            return;
        }
        if (!presence.acquire()) {
            log(QStringLiteral("Another Agent Host already owns incoming sessions; exiting."));
            application.quit();
            return;
        }
        log(QStringLiteral("Saved device identity loaded; incoming sessions are enabled."));
    };
    QObject::connect(&account, &remote::agent::AgentAccountController::localEnrollmentChanged,
                     &application, claimIncomingOwnership);
    QObject::connect(&account, &remote::agent::AgentAccountController::errorMessageChanged,
                     &application,
                     [&] { log(QStringLiteral("Account error: ") + account.errorMessage()); });
    QObject::connect(&sessions, &remote::agent::AgentSessionController::statusChanged, &application,
                     [&] { log(QStringLiteral("Session: ") + sessions.status()); });
    QObject::connect(&sessions, &remote::agent::AgentSessionController::errorMessageChanged,
                     &application,
                     [&] { log(QStringLiteral("Session error: ") + sessions.errorMessage()); });
    QObject::connect(&fileTransfers,
                     &remote::agent::AgentFileTransferController::statusChanged, &application,
                     [&] { log(QStringLiteral("File transfer: ") + fileTransfers.status()); });
    QObject::connect(&fileTransfers,
                     &remote::agent::AgentFileTransferController::errorMessageChanged,
                     &application, [&] {
                         if (!fileTransfers.errorMessage().isEmpty())
                             log(QStringLiteral("File transfer error: ") +
                                 fileTransfers.errorMessage());
                     });
    claimIncomingOwnership();

    std::atomic_bool stopping = false;
    std::thread serviceWatcher([&] {
        serviceConnection.waitForShutdown();
        if (!stopping.load())
            QMetaObject::invokeMethod(
                &application, [&application] { application.quit(); }, Qt::QueuedConnection);
    });
    const int result = application.exec();
    stopping.store(true);
    serviceConnection.close();
    serviceWatcher.join();
    return result;
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return ERROR_INVALID_PARAMETER;
    const auto arguments = parseArguments(argc, argv);
    LocalFree(argv);
    return arguments ? runAgentHost(*arguments) : ERROR_INVALID_PARAMETER;
}
