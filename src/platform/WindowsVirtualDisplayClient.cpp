#include "platform/WindowsVirtualDisplayClient.h"

#if !defined(Q_OS_WIN)
#error WindowsVirtualDisplayClient must only be built for Windows
#endif

#include <QByteArray>

// setupapi.h depends on base Win32 types and is not self-contained in MinGW.
// clang-format off
#include <windows.h>
#include <setupapi.h>
#include <winioctl.h>
// clang-format on

#include <cstddef>

namespace remote::platform {
namespace {

// {9F7DE716-748A-4DF7-8A11-3A5DE2A98475}. This is PlaDesk-owned and must also
// be declared by the signed driver's INF/device-interface registration.
constexpr GUID RemoteVirtualDisplayInterface = {
    0x9f7de716, 0x748a, 0x4df7, {0x8a, 0x11, 0x3a, 0x5d, 0xe2, 0xa9, 0x84, 0x75}};
constexpr DWORD QueryCapabilities =
    CTL_CODE(WindowsVirtualDisplayDeviceType, WindowsVirtualDisplayQueryFunction, METHOD_BUFFERED,
             FILE_READ_DATA);
constexpr DWORD SetMode =
    CTL_CODE(WindowsVirtualDisplayDeviceType, WindowsVirtualDisplaySetModeFunction, METHOD_BUFFERED,
             FILE_READ_DATA | FILE_WRITE_DATA);

HANDLE nativeHandle(void *handle) {
    return static_cast<HANDLE>(handle);
}

QString windowsError(const QString &prefix) {
    return QStringLiteral("%1（Windows 错误 %2）").arg(prefix).arg(GetLastError());
}

} // namespace

WindowsVirtualDisplayClient::WindowsVirtualDisplayClient() {
    static_cast<void>(refresh());
}

WindowsVirtualDisplayClient::~WindowsVirtualDisplayClient() {
    close();
}

bool WindowsVirtualDisplayClient::available() const noexcept {
    return m_device && nativeHandle(m_device) != INVALID_HANDLE_VALUE &&
           validWindowsVirtualDisplayCapabilities(m_capabilities);
}

QList<WindowsVirtualDisplayModeWire> WindowsVirtualDisplayClient::modes() const {
    QList<WindowsVirtualDisplayModeWire> result;
    if (!available())
        return result;
    result.reserve(static_cast<qsizetype>(m_capabilities.modeCount));
    for (std::size_t index = 0; index < m_capabilities.modeCount; ++index)
        result.append(m_capabilities.modes[index]);
    return result;
}

std::optional<WindowsVirtualDisplayModeWire>
WindowsVirtualDisplayClient::activeMode() const noexcept {
    if (!available() || m_capabilities.active == 0)
        return std::nullopt;
    return m_capabilities.activeMode;
}

std::optional<WindowsVirtualDisplayModeWire>
WindowsVirtualDisplayClient::selectMode(const int width, const int height, const int dpiScale,
                                        const int maximumRefreshHz) const noexcept {
    if (width <= 0 || height <= 0 || dpiScale <= 0 || maximumRefreshHz <= 0)
        return std::nullopt;
    return selectWindowsVirtualDisplayMode(
        m_capabilities, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
        static_cast<std::uint32_t>(dpiScale), static_cast<std::uint32_t>(maximumRefreshHz));
}

QSize WindowsVirtualDisplayClient::activeSize() const noexcept {
    return available() && m_capabilities.active
               ? QSize(static_cast<int>(m_capabilities.activeMode.width),
                       static_cast<int>(m_capabilities.activeMode.height))
               : QSize{};
}

QString WindowsVirtualDisplayClient::diagnostic() const {
    return m_diagnostic;
}

void WindowsVirtualDisplayClient::close() {
    if (m_device && nativeHandle(m_device) != INVALID_HANDLE_VALUE)
        CloseHandle(nativeHandle(m_device));
    m_device = nullptr;
    m_capabilities = {};
}

bool WindowsVirtualDisplayClient::refresh() {
    close();
    HDEVINFO devices = SetupDiGetClassDevsW(&RemoteVirtualDisplayInterface, nullptr, nullptr,
                                            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE) {
        m_diagnostic = windowsError(QStringLiteral("无法枚举 PlaDesk 虚拟显示驱动"));
        return false;
    }
    SP_DEVICE_INTERFACE_DATA interfaceData{};
    interfaceData.cbSize = sizeof(interfaceData);
    if (!SetupDiEnumDeviceInterfaces(devices, nullptr, &RemoteVirtualDisplayInterface, 0,
                                     &interfaceData)) {
        SetupDiDestroyDeviceInfoList(devices);
        m_diagnostic = QStringLiteral("未安装经过签名的 PlaDesk 虚拟显示驱动。");
        return false;
    }
    DWORD required = 0;
    SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, nullptr, 0, &required, nullptr);
    if (required < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || required > 64 * 1024) {
        SetupDiDestroyDeviceInfoList(devices);
        m_diagnostic = QStringLiteral("虚拟显示驱动返回了无效设备路径。");
        return false;
    }
    QByteArray detailStorage(static_cast<qsizetype>(required), '\0');
    auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(detailStorage.data());
    detail->cbSize = sizeof(*detail);
    if (!SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, detail, required, nullptr,
                                          nullptr)) {
        SetupDiDestroyDeviceInfoList(devices);
        m_diagnostic = windowsError(QStringLiteral("无法读取虚拟显示设备路径"));
        return false;
    }
    HANDLE device = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    SetupDiDestroyDeviceInfoList(devices);
    if (device == INVALID_HANDLE_VALUE) {
        m_diagnostic = windowsError(QStringLiteral("无法打开虚拟显示驱动"));
        return false;
    }
    WindowsVirtualDisplayCapabilitiesWire capabilities{};
    DWORD returned = 0;
    if (!DeviceIoControl(device, QueryCapabilities, nullptr, 0, &capabilities, sizeof(capabilities),
                         &returned, nullptr) ||
        returned != sizeof(capabilities) || !validWindowsVirtualDisplayCapabilities(capabilities)) {
        CloseHandle(device);
        m_diagnostic = QStringLiteral("虚拟显示驱动协议不兼容或返回无效能力。");
        return false;
    }
    m_device = device;
    m_capabilities = capabilities;
    m_diagnostic.clear();
    return true;
}

bool WindowsVirtualDisplayClient::activate(const WindowsVirtualDisplayModeWire mode) {
    if (!validWindowsVirtualDisplayMode(mode) || !available() || !modes().contains(mode)) {
        m_diagnostic = QStringLiteral("虚拟显示器不支持请求的分辨率、刷新率或缩放。");
        return false;
    }
    return setMode(true, mode);
}

bool WindowsVirtualDisplayClient::deactivate() {
    return setMode(false, {});
}

bool WindowsVirtualDisplayClient::setMode(const bool enabled,
                                          const WindowsVirtualDisplayModeWire mode) {
    if (!available())
        return false;
    WindowsVirtualDisplaySetModeWire request;
    request.enabled = enabled ? 1U : 0U;
    request.mode = mode;
    DWORD returned = 0;
    if (!DeviceIoControl(nativeHandle(m_device), SetMode, &request, sizeof(request), nullptr, 0,
                         &returned, nullptr)) {
        m_diagnostic = windowsError(QStringLiteral("虚拟显示模式切换失败"));
        return false;
    }
    return refresh();
}

} // namespace remote::platform
