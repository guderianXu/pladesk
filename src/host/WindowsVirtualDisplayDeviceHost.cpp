#include "host/WindowsVirtualDisplayDeviceHost.h"

#include <array>
#include <string>
#include <string_view>

namespace remote::host {
namespace {

constexpr wchar_t EnumeratorName[] = L"RemoteVirtualDisplay";
constexpr wchar_t ParentInstance[] = L"HTREE\\ROOT\\0";
constexpr wchar_t InstanceId[] = L"RemoteVirtualDisplay";
constexpr wchar_t HardwareIds[] = L"RemoteVirtualDisplay\0\0";
constexpr wchar_t CompatibleIds[] = L"RemoteVirtualDisplay\0\0";

using SoftwareDeviceHandle = void *;
using CreationCallback = void(WINAPI *)(SoftwareDeviceHandle, HRESULT, void *, PCWSTR);
struct SoftwareDeviceCreateInfo {
    ULONG size;
    PCWSTR instanceId;
    PCWSTR hardwareIds;
    PCWSTR compatibleIds;
    const GUID *containerId;
    ULONG capabilityFlags;
    PCWSTR description;
    PCWSTR location;
    const SECURITY_DESCRIPTOR *securityDescriptor;
};
using CreateSoftwareDevice = HRESULT(WINAPI *)(PCWSTR, PCWSTR, const SoftwareDeviceCreateInfo *,
                                               ULONG, const void *, CreationCallback, void *,
                                               SoftwareDeviceHandle *);
using CloseSoftwareDevice = void(WINAPI *)(SoftwareDeviceHandle);

constexpr ULONG CapabilityRemovable = 0x1;
constexpr ULONG CapabilitySilentInstall = 0x2;
constexpr ULONG CapabilityDriverRequired = 0x8;

bool signedDriverPackageEnabled() noexcept {
    std::array<wchar_t, 32768> executable{};
    const DWORD length =
        GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (length == 0 || length >= executable.size())
        return false;
    std::wstring path(executable.data(), length);
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return false;
    path.resize(slash + 1);
    path += L"virtual-display-driver-status.txt";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    std::array<char, 64> contents{};
    DWORD bytes = 0;
    const bool read = ReadFile(file, contents.data(), static_cast<DWORD>(contents.size()), &bytes,
                               nullptr) != FALSE;
    CloseHandle(file);
    return read && std::string_view(contents.data(), bytes).find("ready") != std::string_view::npos;
}

} // namespace

WindowsVirtualDisplayDeviceHost::WindowsVirtualDisplayDeviceHost() noexcept
    : m_createdEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

WindowsVirtualDisplayDeviceHost::~WindowsVirtualDisplayDeviceHost() {
    stop();
    if (m_createdEvent)
        CloseHandle(m_createdEvent);
    if (m_library)
        FreeLibrary(m_library);
}

bool WindowsVirtualDisplayDeviceHost::start(const DWORD timeoutMs) noexcept {
    if (m_device && SUCCEEDED(m_result.load(std::memory_order_acquire)))
        return true;
    if (!m_createdEvent) {
        m_result.store(HRESULT_FROM_WIN32(GetLastError()), std::memory_order_release);
        return false;
    }
    if (!signedDriverPackageEnabled()) {
        m_result.store(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), std::memory_order_release);
        return false;
    }
    ResetEvent(m_createdEvent);
    m_result.store(E_PENDING, std::memory_order_release);

    if (!m_library)
        m_library = LoadLibraryExW(L"swdevice.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m_library) {
        m_result.store(HRESULT_FROM_WIN32(GetLastError()), std::memory_order_release);
        return false;
    }
    const auto create =
        reinterpret_cast<CreateSoftwareDevice>(GetProcAddress(m_library, "SwDeviceCreate"));
    m_close = reinterpret_cast<CloseSoftwareDevice>(GetProcAddress(m_library, "SwDeviceClose"));
    if (!create || !m_close) {
        m_result.store(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND), std::memory_order_release);
        return false;
    }

    SoftwareDeviceCreateInfo info{};
    info.size = sizeof(info);
    info.instanceId = InstanceId;
    info.hardwareIds = HardwareIds;
    info.compatibleIds = CompatibleIds;
    info.description = L"PlaDesk Virtual Display";
    info.capabilityFlags = CapabilityRemovable | CapabilitySilentInstall | CapabilityDriverRequired;
    const HRESULT begin = create(EnumeratorName, ParentInstance, &info, 0, nullptr,
                                 creationCallback, this, &m_device);
    if (FAILED(begin)) {
        m_device = nullptr;
        m_result.store(begin, std::memory_order_release);
        return false;
    }
    if (WaitForSingleObject(m_createdEvent, timeoutMs) != WAIT_OBJECT_0) {
        m_result.store(HRESULT_FROM_WIN32(ERROR_TIMEOUT), std::memory_order_release);
        return false;
    }
    return SUCCEEDED(m_result.load(std::memory_order_acquire));
}

void WindowsVirtualDisplayDeviceHost::stop() noexcept {
    if (m_device) {
        if (m_close)
            m_close(m_device);
        m_device = nullptr;
    }
    m_result.store(E_PENDING, std::memory_order_release);
}

HRESULT WindowsVirtualDisplayDeviceHost::lastResult() const noexcept {
    return m_result.load(std::memory_order_acquire);
}

void WINAPI WindowsVirtualDisplayDeviceHost::creationCallback(void *, const HRESULT result,
                                                              void *context, PCWSTR) noexcept {
    auto *self = static_cast<WindowsVirtualDisplayDeviceHost *>(context);
    if (!self)
        return;
    self->m_result.store(result, std::memory_order_release);
    if (self->m_createdEvent)
        SetEvent(self->m_createdEvent);
}

} // namespace remote::host
