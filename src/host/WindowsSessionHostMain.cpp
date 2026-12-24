#include "host/WindowsHostIpc.h"
#include "host/WindowsSecureDesktopServer.h"

#include <sddl.h>
#include <shellapi.h>
#include <windows.h>

#include <array>
#include <cwchar>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace {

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

} // namespace

namespace {

int run(const int argc, wchar_t *argv[]) {
    std::uint32_t serviceProcessId = 0;
    std::uint32_t sessionId = 0;
    std::optional<std::array<std::uint8_t, 32>> nonce;
    std::optional<std::array<std::uint8_t, 32>> bridgeNonce;
    std::wstring desktop;
    std::wstring clientSid;
    for (int index = 1; index < argc; index += 2) {
        if (index + 1 >= argc)
            return ERROR_INVALID_PARAMETER;
        const std::wstring_view option(argv[index]);
        const std::wstring_view value(argv[index + 1]);
        if (option == L"--service-pid") {
            if (!parseUnsigned(value, &serviceProcessId))
                return ERROR_INVALID_PARAMETER;
        } else if (option == L"--session-id") {
            if (!parseUnsigned(value, &sessionId))
                return ERROR_INVALID_PARAMETER;
        } else if (option == L"--nonce") {
            nonce = parseNonce(value);
            if (!nonce)
                return ERROR_INVALID_PARAMETER;
        } else if (option == L"--bridge-nonce") {
            bridgeNonce = parseNonce(value);
            if (!bridgeNonce)
                return ERROR_INVALID_PARAMETER;
        } else if (option == L"--client-sid") {
            clientSid = value;
        } else if (option == L"--desktop") {
            if (value != L"default" && value != L"winlogon")
                return ERROR_INVALID_PARAMETER;
            desktop = value;
        } else {
            return ERROR_INVALID_PARAMETER;
        }
    }
    if (serviceProcessId == 0 || sessionId == 0 || !nonce || !bridgeNonce ||
        desktop != L"winlogon" || clientSid.empty())
        return ERROR_INVALID_PARAMETER;

    PSID parsedSid = nullptr;
    if (!ConvertStringSidToSidW(clientSid.c_str(), &parsedSid) || !IsValidSid(parsedSid)) {
        if (parsedSid)
            LocalFree(parsedSid);
        return ERROR_INVALID_SID;
    }
    LPWSTR canonicalSid = nullptr;
    if (!ConvertSidToStringSidW(parsedSid, &canonicalSid)) {
        LocalFree(parsedSid);
        return ERROR_INVALID_SID;
    }
    clientSid = canonicalSid;
    LocalFree(canonicalSid);
    LocalFree(parsedSid);

    DWORD actualSessionId = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &actualSessionId) ||
        actualSessionId != sessionId)
        return ERROR_ACCESS_DENIED;
    std::array<wchar_t, 64> actualDesktop{};
    DWORD desktopBytes = 0;
    if (!GetUserObjectInformationW(
            GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, actualDesktop.data(),
            static_cast<DWORD>(actualDesktop.size() * sizeof(wchar_t)), &desktopBytes))
        return ERROR_ACCESS_DENIED;
    const wchar_t *expectedDesktop = desktop == L"winlogon" ? L"Winlogon" : L"Default";
    if (_wcsicmp(actualDesktop.data(), expectedDesktop) != 0)
        return ERROR_ACCESS_DENIED;
    HANDLE service = OpenProcess(SYNCHRONIZE, FALSE, serviceProcessId);
    if (!service)
        return ERROR_INVALID_HANDLE;
    CloseHandle(service);

    const remote::host::WindowsHostHello hello{remote::host::WindowsHostRole::SessionHost,
                                               GetCurrentProcessId(), sessionId, serviceProcessId,
                                               *nonce};
    remote::host::WindowsHostClientConnection serviceConnection;
    if (serviceConnection.connectAndAuthenticate(
            hello, remote::host::WindowsHostPipeKind::SecureDesktop) !=
        remote::host::WindowsHostIpcError::None)
        return ERROR_ACCESS_DENIED;

    HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent) {
        serviceConnection.close();
        return ERROR_INVALID_HANDLE;
    }
    std::thread watcher([&] {
        serviceConnection.waitForShutdown();
        SetEvent(stopEvent);
    });
    remote::host::WindowsSecureDesktopServer bridge(*bridgeNonce, std::move(clientSid));
    const bool opened = bridge.open();
    if (opened)
        bridge.run(stopEvent);
    serviceConnection.close();
    SetEvent(stopEvent);
    watcher.join();
    CloseHandle(stopEvent);
    return opened ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return ERROR_INVALID_PARAMETER;
    const int result = run(argc, argv);
    LocalFree(argv);
    return result;
}
