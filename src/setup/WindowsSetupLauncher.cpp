#ifdef _WIN32

#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>

#include <array>
#include <cwchar>
#include <string>
#include <vector>

namespace {

#if REMOTE_SETUP_UNINSTALL
constexpr wchar_t ScriptName[] = L"uninstall-host-service.ps1";
constexpr wchar_t WindowTitle[] = L"卸载 PlaDesk";
#else
constexpr wchar_t ScriptName[] = L"install-host-service.ps1";
constexpr wchar_t WindowTitle[] = L"安装 PlaDesk";
#endif

std::wstring modulePath() {
    std::vector<wchar_t> buffer(32768);
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return length == 0 || length >= buffer.size() ? std::wstring{}
                                                  : std::wstring(buffer.data(), length);
}

std::wstring directoryOf(const std::wstring &path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash);
}

std::wstring quoted(const std::wstring &value) {
    return L"\"" + value + L"\"";
}

bool elevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION state{};
    DWORD bytes = 0;
    const bool result =
        GetTokenInformation(token, TokenElevation, &state, sizeof(state), &bytes) != FALSE &&
        state.TokenIsElevated != 0;
    CloseHandle(token);
    return result;
}

DWORD runProcess(const std::wstring &application, std::wstring commandLine,
                 const std::wstring &workingDirectory, const bool wait) {
    std::vector<wchar_t> mutableCommand(commandLine.cbegin(), commandLine.cend());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(application.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                        CREATE_UNICODE_ENVIRONMENT, nullptr,
                        workingDirectory.empty() ? nullptr : workingDirectory.c_str(), &startup,
                        &process)) {
        return GetLastError();
    }
    CloseHandle(process.hThread);
    if (!wait) {
        CloseHandle(process.hProcess);
        return ERROR_SUCCESS;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = ERROR_GEN_FAILURE;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    return exitCode;
}

DWORD requestElevation(const std::wstring &path, const bool silent) {
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    launch.lpVerb = L"runas";
    launch.lpFile = path.c_str();
    launch.lpParameters = silent ? L"--silent" : nullptr;
    launch.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&launch))
        return GetLastError();
#if REMOTE_SETUP_UNINSTALL
    // The elevated process relocates before deleting Program Files. This
    // unelevated image must exit immediately so it does not keep that tree locked.
    CloseHandle(launch.hProcess);
    return ERROR_SUCCESS;
#else
    WaitForSingleObject(launch.hProcess, INFINITE);
    DWORD exitCode = ERROR_GEN_FAILURE;
    GetExitCodeProcess(launch.hProcess, &exitCode);
    CloseHandle(launch.hProcess);
    return exitCode;
#endif
}

#if !REMOTE_SETUP_UNINSTALL
std::wstring defaultInstalledGui() {
    std::array<wchar_t, MAX_PATH + 1> programFiles{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT,
                                programFiles.data())))
        return {};
    return std::wstring(programFiles.data()) + L"\\PlaDesk Host\\pladesk.exe";
}
#endif

#if REMOTE_SETUP_UNINSTALL
DWORD relocateUninstaller(const std::wstring &path) {
    std::array<wchar_t, MAX_PATH + 1> tempRoot{};
    const DWORD length = GetTempPathW(static_cast<DWORD>(tempRoot.size()), tempRoot.data());
    if (length == 0 || length >= tempRoot.size())
        return GetLastError();
    const std::wstring tempDirectory = std::wstring(tempRoot.data(), length) + L"PlaDeskUninstall-" +
                                       std::to_wstring(GetCurrentProcessId()) + L"-" +
                                       std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(tempDirectory.c_str(), nullptr))
        return GetLastError();
    const std::wstring relocatedExe = tempDirectory + L"\\pladesk-uninstall.exe";
    const std::wstring sourceScript = directoryOf(path) + L"\\" + ScriptName;
    const std::wstring relocatedScript = tempDirectory + L"\\" + ScriptName;
    if (!CopyFileW(path.c_str(), relocatedExe.c_str(), TRUE) ||
        !CopyFileW(sourceScript.c_str(), relocatedScript.c_str(), TRUE)) {
        return GetLastError();
    }
    const std::wstring command =
        quoted(relocatedExe) + L" --relocated " + std::to_wstring(GetCurrentProcessId());
    return runProcess(relocatedExe, command, tempDirectory, false);
}

void scheduleRelocatedCleanup(const std::wstring &path) {
    const std::wstring directory = directoryOf(path);
    MoveFileExW((directory + L"\\" + ScriptName).c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    MoveFileExW(directory.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}
#endif

DWORD runSetupScript(const std::wstring &launcherPath) {
    const std::wstring script = directoryOf(launcherPath) + L"\\" + ScriptName;
    const DWORD attributes = GetFileAttributesW(script.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return ERROR_FILE_NOT_FOUND;

    std::array<wchar_t, MAX_PATH + 1> windowsDirectory{};
    const UINT length =
        GetWindowsDirectoryW(windowsDirectory.data(), static_cast<UINT>(windowsDirectory.size()));
    if (length == 0 || length >= windowsDirectory.size())
        return GetLastError();
    const std::wstring powershell = std::wstring(windowsDirectory.data(), length) +
                                    L"\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    const std::wstring command =
        quoted(powershell) + L" -NoProfile -ExecutionPolicy RemoteSigned -File " + quoted(script);
    return runProcess(powershell, command, directoryOf(launcherPath), true);
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    const std::wstring path = modulePath();
    if (path.empty())
        return ERROR_FILE_NOT_FOUND;
    int commandArgumentCount = 0;
    wchar_t **commandArguments = CommandLineToArgvW(GetCommandLineW(), &commandArgumentCount);
    bool silent = false;
#if !REMOTE_SETUP_UNINSTALL
    silent = commandArguments && commandArgumentCount == 2 &&
             std::wcscmp(commandArguments[1], L"--silent") == 0;
#endif
    if (commandArguments)
        LocalFree(commandArguments);
    if (!elevated()) {
        const DWORD result = requestElevation(path, silent);
#if !REMOTE_SETUP_UNINSTALL
        // A failed update leaves the prior installed runtime intact. Reopen it
        // as the original ordinary user so a cancelled UAC prompt or install
        // failure never strands the user without a running UI.
        const std::wstring installedGui = defaultInstalledGui();
        if (!installedGui.empty() && GetFileAttributesW(installedGui.c_str()) != INVALID_FILE_ATTRIBUTES)
            static_cast<void>(runProcess(installedGui, quoted(installedGui),
                                         directoryOf(installedGui), false));
#endif
        return static_cast<int>(result);
    }

#if REMOTE_SETUP_UNINSTALL
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool relocated = argv && argc == 3 && std::wcscmp(argv[1], L"--relocated") == 0;
    DWORD parentProcessId = 0;
    if (relocated)
        parentProcessId = std::wcstoul(argv[2], nullptr, 10);
    if (argv)
        LocalFree(argv);
    if (!relocated)
        return static_cast<int>(relocateUninstaller(path));
    if (parentProcessId != 0) {
        HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parentProcessId);
        if (parent) {
            WaitForSingleObject(parent, 15000);
            CloseHandle(parent);
        }
    }
#endif

    const DWORD result = runSetupScript(path);
    if (result == ERROR_SUCCESS && !silent) {
#if REMOTE_SETUP_UNINSTALL
        MessageBoxW(nullptr, L"PlaDesk 主机服务和程序已卸载。", WindowTitle,
                    MB_OK | MB_ICONINFORMATION);
#else
        MessageBoxW(nullptr, L"PlaDesk 已安装，主机服务正在运行。可从开始菜单打开 PlaDesk。",
                    WindowTitle, MB_OK | MB_ICONINFORMATION);
#endif
    } else if (result != ERROR_SUCCESS && !silent) {
        const std::wstring message = L"操作未完成，错误代码：" + std::to_wstring(result) +
                                     L"。请查看 PowerShell 窗口中的错误信息。";
        MessageBoxW(nullptr, message.c_str(), WindowTitle, MB_OK | MB_ICONERROR);
    }
#if REMOTE_SETUP_UNINSTALL
    scheduleRelocatedCleanup(path);
#endif
    return static_cast<int>(result);
}

#endif
