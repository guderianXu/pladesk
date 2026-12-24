#ifdef _WIN32
#include <windows.h>
#endif

#ifdef _WIN32
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <userenv.h>
#endif

#include <array>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <string>
#include <vector>

namespace remote::update::helper {

enum class ReplacementDecision { LaunchNew, RestoreBackup, ScheduleReboot, Abort };

// SC_MANAGER_CONNECT (0x0001) is required by OpenServiceW, while
// SC_MANAGER_ENUMERATE_SERVICE (0x0004) is required for enumeration.
constexpr unsigned long ServiceManagerAccessMask = 0x0001u | 0x0004u;

// Kept platform-neutral so that the command contract can be regression-tested
// on the Linux build host. Windows canonicalizes these paths again before use.
bool hasStrictCommandShape(int argc) {
    return argc == 5;
}
bool hasStrictApplyCommandShape(int argc) {
    return argc == 6;
}

bool isRetryableMoveError(const unsigned long error) {
    return error == 5u || error == 32u || error == 33u;
}

namespace {

bool hasDotComponent(const std::wstring &path) {
    std::size_t begin = 0;
    while (begin < path.size()) {
        const std::size_t end = path.find_first_of(L"\\/", begin);
        const std::wstring component = path.substr(begin, end - begin);
        if (component == L"." || component == L"..")
            return true;
        if (end == std::wstring::npos)
            break;
        begin = end + 1;
    }
    return false;
}

bool isAbsoluteLocalWindowsPath(const std::wstring &path) {
    return path.size() >= 3 && std::iswalpha(path[0]) && path[1] == L':' &&
           (path[2] == L'\\' || path[2] == L'/');
}

bool equalPath(const std::wstring &left, const std::wstring &right) {
    if (left.size() != right.size())
        return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        wchar_t a = left[index] == L'/' ? L'\\' : left[index];
        wchar_t b = right[index] == L'/' ? L'\\' : right[index];
        if (std::towlower(a) != std::towlower(b))
            return false;
    }
    return true;
}

} // namespace

bool isSafeUpdatePaths(const std::wstring &staged, const std::wstring &target) {
    if (!isAbsoluteLocalWindowsPath(staged) || !isAbsoluteLocalWindowsPath(target) ||
        hasDotComponent(staged) || hasDotComponent(target))
        return false;
    static constexpr wchar_t targetName[] = L"pladesk.exe";
    const std::size_t filename = target.find_last_of(L"\\/");
    if (filename == std::wstring::npos || !equalPath(target.substr(filename + 1), targetName))
        return false;
    return equalPath(staged, target + L".update");
}

bool isSafeRuntimeUpdatePaths(const std::wstring &staged, const std::wstring &installRoot) {
    if (!isAbsoluteLocalWindowsPath(staged) || !isAbsoluteLocalWindowsPath(installRoot) ||
        hasDotComponent(staged) || hasDotComponent(installRoot))
        return false;
    const std::size_t stagedName = staged.find_last_of(L"\\/");
    const std::size_t rootName = installRoot.find_last_of(L"\\/");
    if (stagedName == std::wstring::npos || rootName == std::wstring::npos ||
        rootName + 1 >= installRoot.size())
        return false;
    const std::wstring name = staged.substr(stagedName + 1);
    static constexpr wchar_t prefix[] = L"remote-runtime-";
    static constexpr wchar_t suffix[] = L".zip.update";
    if (name.size() <= std::size(prefix) - 1 + std::size(suffix) - 1 ||
        !equalPath(name.substr(0, std::size(prefix) - 1), prefix) ||
        !equalPath(name.substr(name.size() - (std::size(suffix) - 1)), suffix))
        return false;
    const std::wstring version = name.substr(
        std::size(prefix) - 1, name.size() - (std::size(prefix) - 1) - (std::size(suffix) - 1));
    int dots = 0;
    bool digitSinceDot = false;
    for (wchar_t character : version) {
        if (character == L'.') {
            if (!digitSinceDot || ++dots > 2)
                return false;
            digitSinceDot = false;
        } else if (character >= L'0' && character <= L'9') {
            digitSinceDot = true;
        } else {
            return false;
        }
    }
    return dots == 2 && digitSinceDot;
}

std::wstring rollbackBackupPath(const std::wstring &target, const std::wstring &nonce) {
    if (!isSafeUpdatePaths(target + L".update", target) || nonce.size() != 32)
        return {};
    for (wchar_t character : nonce) {
        if (!((character >= L'0' && character <= L'9') || (character >= L'a' && character <= L'f')))
            return {};
    }
    return target + L".rollback-" + nonce;
}

bool isSafeRollbackBackupPath(const std::wstring &backup, const std::wstring &target) {
    const std::wstring prefix = target + L".rollback-";
    if (backup.size() != prefix.size() + 32 || !equalPath(backup.substr(0, prefix.size()), prefix))
        return false;
    return backup == rollbackBackupPath(target, backup.substr(prefix.size()));
}

ReplacementDecision replacementDecision(bool replaced, bool launched, bool rebootQueued) {
    if (replaced && launched)
        return ReplacementDecision::LaunchNew;
    if (replaced)
        return ReplacementDecision::RestoreBackup;
    return rebootQueued ? ReplacementDecision::ScheduleReboot : ReplacementDecision::Abort;
}

} // namespace remote::update::helper

#ifdef _WIN32
namespace {

using remote::update::helper::isSafeRollbackBackupPath;
using remote::update::helper::isSafeUpdatePaths;
using remote::update::helper::rollbackBackupPath;

constexpr DWORD WaitForOwnerMilliseconds = 60'000;
constexpr DWORD GracefulStopMilliseconds = 15'000;
constexpr DWORD ForcedStopMilliseconds = 10'000;
constexpr DWORD MoveRetryMilliseconds = 20'000;

bool parsePid(const wchar_t *text, DWORD *pid) {
    if (!text || !*text || !pid)
        return false;
    wchar_t *end = nullptr;
    const unsigned long value = std::wcstoul(text, &end, 10);
    if (!end || *end != L'\0' || value == 0 || value > MAXDWORD)
        return false;
    *pid = static_cast<DWORD>(value);
    return true;
}

bool hasAbsoluteInputPath(const wchar_t *path) {
    return path && std::wcslen(path) >= 3 && path[1] == L':' &&
           (path[2] == L'\\' || path[2] == L'/') &&
           ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'));
}

std::wstring fullPath(const wchar_t *path) {
    if (!hasAbsoluteInputPath(path))
        return {};
    const DWORD required = GetFullPathNameW(path, 0, nullptr, nullptr);
    if (!required)
        return {};
    std::vector<wchar_t> buffer(required);
    const DWORD length = GetFullPathNameW(path, required, buffer.data(), nullptr);
    if (!length || length >= required)
        return {};
    return std::wstring(buffer.data(), length);
}

std::wstring existingCanonicalPath(const std::wstring &path) {
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return {};
    const DWORD required = GetFinalPathNameByHandleW(file, nullptr, 0, FILE_NAME_NORMALIZED);
    std::vector<wchar_t> buffer(required ? required : 1);
    const DWORD length =
        required ? GetFinalPathNameByHandleW(file, buffer.data(), required, FILE_NAME_NORMALIZED)
                 : 0;
    CloseHandle(file);
    if (!length || length >= required)
        return {};
    std::wstring result(buffer.data(), length);
    // QueryFullProcessImageNameW returns a DOS path, while the final path API
    // commonly prefixes the same local path with \\?\ . Compare one representation.
    if (result.rfind(L"\\\\?\\", 0) == 0)
        result.erase(0, 4);
    return result;
}

bool equalCanonicalPath(const std::wstring &left, const std::wstring &right) {
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool decodeHash(const wchar_t *text, std::array<unsigned char, 32> *expected) {
    if (!text || !expected || std::wcslen(text) != 64)
        return false;
    for (std::size_t index = 0; index < expected->size(); ++index) {
        auto nibble = [](wchar_t value) -> int {
            if (value >= L'0' && value <= L'9')
                return value - L'0';
            if (value >= L'a' && value <= L'f')
                return value - L'a' + 10;
            if (value >= L'A' && value <= L'F')
                return value - L'A' + 10;
            return -1;
        };
        const int high = nibble(text[index * 2]);
        const int low = nibble(text[index * 2 + 1]);
        if (high < 0 || low < 0)
            return false;
        (*expected)[index] = static_cast<unsigned char>((high << 4) | low);
    }
    return true;
}

bool sha256File(const std::wstring &path, std::array<unsigned char, 32> *digest) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    HANDLE file = INVALID_HANDLE_VALUE;
    bool ok = false;
    DWORD objectSize = 0;
    DWORD returned = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize),
                          sizeof(objectSize), &returned, 0) < 0)
        goto cleanup;
    {
        std::vector<unsigned char> object(objectSize);
        if (BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) < 0)
            goto cleanup;
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            goto cleanup;
        std::array<unsigned char, 256 * 1024> buffer{};
        for (;;) {
            DWORD read = 0;
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr))
                goto cleanup;
            if (read == 0)
                break;
            if (BCryptHashData(hash, buffer.data(), read, 0) < 0)
                goto cleanup;
        }
        ok = BCryptFinishHash(hash, digest->data(), static_cast<ULONG>(digest->size()), 0) >= 0;
    }
cleanup:
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    if (hash)
        BCryptDestroyHash(hash);
    if (algorithm)
        BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok;
}

std::wstring uniqueRollbackBackupPath(const std::wstring &target) {
    std::array<unsigned char, 16> random{};
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return {};
    static constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring nonce;
    nonce.reserve(random.size() * 2);
    for (unsigned char value : random) {
        nonce.push_back(hex[value >> 4]);
        nonce.push_back(hex[value & 0x0f]);
    }
    const std::wstring backup = rollbackBackupPath(target, nonce);
    return isSafeRollbackBackupPath(backup, target) ? backup : std::wstring{};
}

bool launchAsInteractiveUser(const std::wstring &target) {
    HWND shell = GetShellWindow();
    if (!shell)
        shell = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD shellPid = 0;
    if (shell)
        GetWindowThreadProcessId(shell, &shellPid);
    HANDLE shellProcess =
        shellPid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, shellPid) : nullptr;
    HANDLE shellToken = nullptr;
    HANDLE primaryToken = nullptr;
    bool started = false;
    if (shellProcess &&
        OpenProcessToken(shellProcess, TOKEN_QUERY | TOKEN_DUPLICATE, &shellToken) &&
        DuplicateTokenEx(shellToken,
                         TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY |
                             TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
                         nullptr, SecurityImpersonation, TokenPrimary, &primaryToken)) {
        void *environment = nullptr;
        const bool hasEnvironment =
            CreateEnvironmentBlock(&environment, primaryToken, FALSE) != FALSE;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        std::wstring command = L"\"" + target + L"\"";
        const std::filesystem::path workingDirectory = std::filesystem::path(target).parent_path();
        started = CreateProcessWithTokenW(
                      primaryToken, LOGON_WITH_PROFILE, target.c_str(), command.data(),
                      hasEnvironment ? CREATE_UNICODE_ENVIRONMENT : 0, environment,
                      workingDirectory.c_str(), &startup, &process) != FALSE;
        if (started) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
        if (environment)
            DestroyEnvironmentBlock(environment);
    }
    if (primaryToken)
        CloseHandle(primaryToken);
    if (shellToken)
        CloseHandle(shellToken);
    if (shellProcess)
        CloseHandle(shellProcess);
    return started;
}

std::wstring randomNonce() {
    std::array<unsigned char, 16> random{};
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return {};
    static constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring nonce;
    nonce.reserve(random.size() * 2);
    for (unsigned char value : random) {
        nonce.push_back(hex[value >> 4]);
        nonce.push_back(hex[value & 0x0f]);
    }
    return nonce;
}

bool runAndWait(const std::wstring &application, std::wstring command) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(application.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return false;
    CloseHandle(process.hThread);
    const DWORD wait = WaitForSingleObject(process.hProcess, 120'000);
    DWORD exitCode = 1;
    const bool ok =
        wait == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &exitCode) && exitCode == 0;
    CloseHandle(process.hProcess);
    return ok;
}

bool extractRuntimeArchive(const std::wstring &archive, const std::wstring &destination) {
    std::array<wchar_t, MAX_PATH + 1> systemDirectory{};
    const UINT length = GetSystemDirectoryW(systemDirectory.data(), MAX_PATH);
    if (!length || length >= MAX_PATH)
        return false;
    const std::wstring tar = std::wstring(systemDirectory.data(), length) + L"\\tar.exe";
    if (GetFileAttributesW(tar.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;
    std::wstring command = L"\"" + tar + L"\" -xf \"" + archive + L"\" -C \"" + destination + L"\"";
    return runAndWait(tar, std::move(command));
}

bool hasRequiredRuntime(const std::filesystem::path &root) {
    static constexpr const wchar_t *required[] = {
        L"pladesk.exe", L"pladesk-updater.exe", L"pladesk-host-service.exe", L"pladesk-agent-host.exe",
        L"pladesk-session-host.exe"};
    std::error_code error;
    for (const wchar_t *name : required) {
        if (!std::filesystem::is_regular_file(root / name, error) || error)
            return false;
    }
    return true;
}

std::filesystem::path extractedRuntimeRoot(const std::filesystem::path &staging) {
    std::error_code error;
    std::filesystem::path result;
    std::size_t count = 0;
    for (const auto &entry : std::filesystem::directory_iterator(staging, error)) {
        if (error || !entry.is_directory(error))
            continue;
        result = entry.path();
        ++count;
    }
    return !error && count == 1 && hasRequiredRuntime(result) ? result : std::filesystem::path{};
}

bool pathWithin(const std::wstring &path, const std::wstring &parent) {
    if (path.size() <= parent.size() || _wcsnicmp(path.c_str(), parent.c_str(), parent.size()) != 0)
        return false;
    return path[parent.size()] == L'\\' || path[parent.size()] == L'/';
}

std::wstring programFilesPath() {
    std::array<wchar_t, MAX_PATH> buffer{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT,
                                buffer.data())))
        return {};
    return existingCanonicalPath(buffer.data());
}

std::wstring commonAppDataPath() {
    std::array<wchar_t, MAX_PATH> buffer{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, SHGFP_TYPE_CURRENT,
                                buffer.data())))
        return {};
    return buffer.data();
}

void appendUpdateLog(const int code, const wchar_t *message) {
    const std::wstring common = commonAppDataPath();
    if (common.empty())
        return;
    const std::wstring root = common + L"\\PlaDesk";
    if (!CreateDirectoryW(root.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return;
    const std::wstring path = root + L"\\update.log";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart == 0) {
        const wchar_t marker = 0xfeff;
        DWORD written = 0;
        WriteFile(file, &marker, sizeof(marker), &written, nullptr);
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t prefix[96]{};
    std::swprintf(prefix, std::size(prefix), L"[%04u-%02u-%02u %02u:%02u:%02u] code=%d ", now.wYear,
                  now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, code);
    const std::wstring line = std::wstring(prefix) + (message ? message : L"") + L"\r\n";
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size() * sizeof(wchar_t)), &written,
              nullptr);
    FlushFileBuffers(file);
    CloseHandle(file);
}

void reportUpdateFailure(const int code, const wchar_t *message) {
    appendUpdateLog(code, message);
    const std::wstring detail =
        std::wstring(message ? message : L"PlaDesk 更新失败。") +
        L"\n\n旧版本已尽量恢复并重新启动。诊断日志：\nC:\\ProgramData\\PlaDesk\\update.log";
    MessageBoxW(nullptr, detail.c_str(), L"PlaDesk 更新失败",
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

bool movePathWithRetry(const std::wstring &from, const std::wstring &to, const DWORD flags) {
    const ULONGLONG deadline = GetTickCount64() + MoveRetryMilliseconds;
    do {
        if (MoveFileExW(from.c_str(), to.c_str(), flags))
            return true;
        if (!remote::update::helper::isRetryableMoveError(GetLastError()))
            return false;
        Sleep(100);
    } while (GetTickCount64() < deadline);
    return MoveFileExW(from.c_str(), to.c_str(), flags) != FALSE;
}

std::wstring modulePath() {
    std::vector<wchar_t> buffer(32768);
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return length && length < buffer.size() ? std::wstring(buffer.data(), length) : std::wstring{};
}

std::wstring quoted(const std::wstring &value) {
    return L"\"" + value + L"\"";
}

bool launchProtectedApply(const DWORD ownerPid, const std::wstring &staged,
                          const std::wstring &installRoot, const wchar_t *hash) {
    const std::wstring programFiles = programFilesPath();
    const std::wstring source = existingCanonicalPath(modulePath());
    const std::wstring installedUpdater =
        existingCanonicalPath(installRoot + L"\\pladesk-updater.exe");
    const std::wstring nonce = randomNonce();
    if (programFiles.empty() || source.empty() || installedUpdater.empty() || nonce.empty() ||
        !equalCanonicalPath(source, installedUpdater))
        return false;

    const std::wstring maintenanceRoot = programFiles + L"\\PlaDesk Maintenance";
    if (!CreateDirectoryW(maintenanceRoot.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    const std::wstring child = maintenanceRoot + L"\\pladesk-maintenance-" + nonce + L".exe";
    if (!CopyFileW(source.c_str(), child.c_str(), TRUE))
        return false;

    std::wstring command = quoted(child) + L" --apply " + std::to_wstring(ownerPid) + L" " +
                           quoted(staged) + L" " + quoted(installRoot) + L" " + hash;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const BOOL started =
        CreateProcessW(child.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, maintenanceRoot.c_str(), &startup, &process);
    if (!started) {
        DeleteFileW(child.c_str());
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    MoveFileExW(child.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return true;
}

bool processImagePath(HANDLE process, std::wstring *image) {
    DWORD length = 32768;
    std::vector<wchar_t> buffer(length);
    if (!QueryFullProcessImageNameW(process, 0, buffer.data(), &length))
        return false;
    *image = std::wstring(buffer.data(), length);
    return true;
}

std::vector<DWORD> processesUsingTarget(const std::wstring &canonicalTarget) {
    std::vector<DWORD> result;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return result;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            HANDLE process =
                OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
                            FALSE, entry.th32ProcessID);
            if (!process)
                continue;
            std::wstring image;
            if (processImagePath(process, &image) && equalCanonicalPath(image, canonicalTarget))
                result.push_back(entry.th32ProcessID);
            CloseHandle(process);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

BOOL CALLBACK closeWindowsForProcess(HWND window, LPARAM processId) {
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner == static_cast<DWORD>(processId) && IsWindowVisible(window))
        PostMessageW(window, WM_CLOSE, 0, 0);
    return TRUE;
}

bool waitForTargetProcessesToExit(const std::wstring &canonicalTarget, DWORD timeout) {
    const ULONGLONG deadline = GetTickCount64() + timeout;
    do {
        if (processesUsingTarget(canonicalTarget).empty())
            return true;
        Sleep(100);
    } while (GetTickCount64() < deadline);
    return processesUsingTarget(canonicalTarget).empty();
}

void stopMatchingProcesses(const std::wstring &canonicalTarget) {
    const auto pids = processesUsingTarget(canonicalTarget);
    for (DWORD pid : pids)
        EnumWindows(closeWindowsForProcess, static_cast<LPARAM>(pid));
    if (waitForTargetProcessesToExit(canonicalTarget, GracefulStopMilliseconds))
        return;
    for (DWORD pid : processesUsingTarget(canonicalTarget)) {
        HANDLE process =
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
        if (!process)
            continue;
        std::wstring image;
        if (processImagePath(process, &image) && equalCanonicalPath(image, canonicalTarget))
            TerminateProcess(process, 0);
        CloseHandle(process);
    }
    waitForTargetProcessesToExit(canonicalTarget, ForcedStopMilliseconds);
}

// A service is eligible only when SCM's configured executable, after removing
// its command-line suffix, is the exact canonical pladesk.exe being updated.
std::wstring executableFromServiceCommand(const wchar_t *command) {
    if (!command)
        return {};
    std::wstring value(command);
    if (value.empty())
        return {};
    if (value.front() == L'\"') {
        const std::size_t end = value.find(L'\"', 1);
        return end == std::wstring::npos ? std::wstring{} : value.substr(1, end - 1);
    }
    const std::size_t end = value.find_first_of(L" \t");
    return value.substr(0, end);
}

struct ManagedService {
    std::wstring name;
    bool wasRunning = false;
};

void waitForServiceStop(SC_HANDLE service, DWORD timeout) {
    const ULONGLONG deadline = GetTickCount64() + timeout;
    SERVICE_STATUS_PROCESS status{};
    DWORD statusBytes = 0;
    do {
        if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                  reinterpret_cast<BYTE *>(&status), sizeof(status),
                                  &statusBytes) ||
            status.dwCurrentState == SERVICE_STOPPED)
            return;
        Sleep(100);
    } while (GetTickCount64() < deadline);
}

std::vector<ManagedService> stopServicesUsingTarget(const std::wstring &canonicalTarget) {
    std::vector<ManagedService> matched;
    SC_HANDLE manager = OpenSCManagerW(
        nullptr, nullptr, static_cast<DWORD>(remote::update::helper::ServiceManagerAccessMask));
    if (!manager)
        return matched;
    DWORD bytesNeeded = 0, services = 0, resume = 0;
    EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, nullptr,
                          0, &bytesNeeded, &services, &resume, nullptr);
    std::vector<unsigned char> buffer(bytesNeeded ? bytesNeeded : 1);
    if (!bytesNeeded || !EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
                                               SERVICE_STATE_ALL, buffer.data(), bytesNeeded,
                                               &bytesNeeded, &services, &resume, nullptr)) {
        CloseServiceHandle(manager);
        return matched;
    }
    const auto *entries = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW *>(buffer.data());
    for (DWORD index = 0; index < services; ++index) {
        SC_HANDLE service =
            OpenServiceW(manager, entries[index].lpServiceName,
                         SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_STOP);
        if (!service)
            continue;
        DWORD configBytes = 0;
        QueryServiceConfigW(service, nullptr, 0, &configBytes);
        std::vector<unsigned char> configBuffer(configBytes ? configBytes : 1);
        auto *config = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(configBuffer.data());
        if (configBytes && QueryServiceConfigW(service, config, configBytes, &configBytes)) {
            const std::wstring configured =
                existingCanonicalPath(executableFromServiceCommand(config->lpBinaryPathName));
            if (!configured.empty() && equalCanonicalPath(configured, canonicalTarget)) {
                SERVICE_STATUS_PROCESS status{};
                DWORD statusBytes = 0;
                const bool running = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                                          reinterpret_cast<BYTE *>(&status),
                                                          sizeof(status), &statusBytes) &&
                                     status.dwCurrentState != SERVICE_STOPPED;
                if (running) {
                    SERVICE_STATUS ignored{};
                    ControlService(service, SERVICE_CONTROL_STOP, &ignored);
                    waitForServiceStop(service, GracefulStopMilliseconds);
                }
                matched.push_back({entries[index].lpServiceName, running});
            }
        }
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return matched;
}

bool startServices(const std::vector<ManagedService> &services) {
    bool allStarted = true;
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        return services.empty();
    for (const auto &managed : services) {
        if (!managed.wasRunning)
            continue;
        SC_HANDLE service = OpenServiceW(manager, managed.name.c_str(), SERVICE_START);
        if (!service || (!StartServiceW(service, 0, nullptr) &&
                         GetLastError() != ERROR_SERVICE_ALREADY_RUNNING))
            allStarted = false;
        if (service)
            CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
    return allStarted;
}

bool hasRunningService(const std::vector<ManagedService> &services) {
    for (const auto &managed : services) {
        if (managed.wasRunning)
            return true;
    }
    return false;
}

bool scheduleRebootReplacement(const std::wstring &staged, const std::wstring &target) {
    // Keep the currently running target intact. At reboot the verified staged
    // file replaces it; if Windows cannot perform the pending move, both the
    // old target and staged recovery candidate remain available.
    return MoveFileExW(staged.c_str(), target.c_str(),
                       MOVEFILE_DELAY_UNTIL_REBOOT | MOVEFILE_REPLACE_EXISTING) != FALSE;
}

bool restoreBackup(const std::wstring &target, const std::wstring &backup) {
    return ReplaceFileW(target.c_str(), backup.c_str(), nullptr, REPLACEFILE_WRITE_THROUGH, nullptr,
                        nullptr) != FALSE;
}

void restartOldTargetIfNeeded(const std::vector<ManagedService> &services,
                              const std::wstring &canonicalTarget, const std::wstring &target) {
    if (hasRunningService(services)) {
        startServices(services);
    } else if (processesUsingTarget(canonicalTarget).empty()) {
        launchAsInteractiveUser(target);
    }
}

} // namespace

#ifndef REMOTE_UPDATER_UNIT_TEST
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool applyMode = argv && remote::update::helper::hasStrictApplyCommandShape(argc) &&
                           std::wcscmp(argv[1], L"--apply") == 0;
    if (!argv || (!applyMode && !remote::update::helper::hasStrictCommandShape(argc))) {
        if (argv)
            LocalFree(argv);
        reportUpdateFailure(2, L"更新助手收到的参数无效。");
        return 2;
    }
    const int argument = applyMode ? 2 : 1;
    DWORD pid = 0;
    std::array<unsigned char, 32> expected{};
    const std::wstring staged = fullPath(argv[argument + 1]);
    const std::wstring installRoot = fullPath(argv[argument + 2]);
    const std::wstring expectedText = argv[argument + 3];
    const bool argumentsValid =
        parsePid(argv[argument], &pid) && decodeHash(expectedText.c_str(), &expected) &&
        remote::update::helper::isSafeRuntimeUpdatePaths(staged, installRoot);
    LocalFree(argv);
    if (!argumentsValid) {
        reportUpdateFailure(2, L"更新路径、进程或文件摘要参数无效。");
        return 2;
    }

    const std::wstring canonicalStaged = existingCanonicalPath(staged);
    const std::wstring canonicalRoot = existingCanonicalPath(installRoot);
    const std::wstring canonicalProgramFiles = programFilesPath();
    std::array<unsigned char, 32> actual{};
    if (canonicalStaged.empty() || canonicalRoot.empty() || canonicalProgramFiles.empty() ||
        !remote::update::helper::isSafeRuntimeUpdatePaths(canonicalStaged, canonicalRoot) ||
        !pathWithin(canonicalRoot, canonicalProgramFiles) ||
        !hasRequiredRuntime(std::filesystem::path(canonicalRoot)) || !sha256File(staged, &actual) ||
        actual != expected) {
        reportUpdateFailure(3, L"更新目标不是受保护的 PlaDesk 安装目录，或下载文件校验失败。");
        return 3;
    }
    const std::wstring installedGui = canonicalRoot + L"\\pladesk.exe";
    if (!applyMode) {
        if (launchProtectedApply(pid, canonicalStaged, canonicalRoot, expectedText.c_str())) {
            appendUpdateLog(0, L"管理员更新助手已把安装任务交给受保护的维护进程。");
            return 0;
        }
        launchAsInteractiveUser(installedGui);
        reportUpdateFailure(4, L"无法启动受保护的维护进程。");
        return 4;
    }
    appendUpdateLog(0, L"受保护的维护进程开始应用完整运行时更新。");
    const std::wstring nonce = randomNonce();
    if (nonce.empty()) {
        launchAsInteractiveUser(installedGui);
        reportUpdateFailure(4, L"无法创建安全的更新事务标识。");
        return 4;
    }
    const std::filesystem::path staging = canonicalRoot + L".update-staged-" + nonce;
    const std::filesystem::path backup = canonicalRoot + L".rollback-" + nonce;
    std::error_code fileError;
    std::filesystem::create_directory(staging, fileError);
    if (fileError || !extractRuntimeArchive(staged, staging.wstring())) {
        launchAsInteractiveUser(installedGui);
        reportUpdateFailure(4, L"无法解压完整运行时更新包。");
        return 4;
    }
    const std::filesystem::path payload = extractedRuntimeRoot(staging);
    if (payload.empty()) {
        std::filesystem::remove_all(staging, fileError);
        launchAsInteractiveUser(installedGui);
        reportUpdateFailure(4, L"更新包的目录结构或必需程序不完整。");
        return 4;
    }
    if (HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        WaitForSingleObject(process, WaitForOwnerMilliseconds);
        CloseHandle(process);
    }

    const std::wstring oldService = canonicalRoot + L"\\pladesk-host-service.exe";
    const auto services = stopServicesUsingTarget(existingCanonicalPath(oldService));
    for (const wchar_t *name : {L"pladesk.exe", L"pladesk-updater.exe", L"pladesk-agent-host.exe",
                                L"pladesk-session-host.exe"}) {
        const std::wstring processPath = existingCanonicalPath(canonicalRoot + L"\\" + name);
        if (!processPath.empty())
            stopMatchingProcesses(processPath);
    }
    const bool oldMoved =
        movePathWithRetry(canonicalRoot, backup.wstring(), MOVEFILE_WRITE_THROUGH);
    const bool newMoved =
        oldMoved && movePathWithRetry(payload.wstring(), canonicalRoot, MOVEFILE_WRITE_THROUGH);
    if (!oldMoved || !newMoved) {
        if (oldMoved && GetFileAttributesW(canonicalRoot.c_str()) == INVALID_FILE_ATTRIBUTES)
            movePathWithRetry(backup.wstring(), canonicalRoot, MOVEFILE_WRITE_THROUGH);
        startServices(services);
        launchAsInteractiveUser(installedGui);
        std::filesystem::remove_all(staging, fileError);
        reportUpdateFailure(5, L"运行中的进程或系统组件仍占用安装目录，更新已回滚。");
        return 4;
    }
    const bool serviceStarted = startServices(services);
    const bool launched = serviceStarted && launchAsInteractiveUser(installedGui);
    if (!serviceStarted || !launched) {
        stopServicesUsingTarget(
            existingCanonicalPath(canonicalRoot + L"\\pladesk-host-service.exe"));
        const std::wstring newGui = existingCanonicalPath(installedGui);
        if (!newGui.empty())
            stopMatchingProcesses(newGui);
        std::filesystem::remove_all(canonicalRoot, fileError);
        movePathWithRetry(backup.wstring(), canonicalRoot, MOVEFILE_WRITE_THROUGH);
        startServices(services);
        launchAsInteractiveUser(installedGui);
        reportUpdateFailure(6, L"新版本服务或界面启动失败，已恢复旧版本。");
        return 6;
    }
    std::filesystem::remove_all(backup, fileError);
    std::filesystem::remove_all(staging, fileError);
    DeleteFileW(staged.c_str());
    appendUpdateLog(0, L"完整运行时更新成功，服务和用户界面均已重新启动。");
    return 0;
}
#endif
#endif
