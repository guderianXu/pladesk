#pragma once

#define NOMINMAX
// The WDK headers have an intentional dependency order.
// clang-format off
#include <windows.h>
#include <wudfwdm.h>
#include <wdf.h>
#include <iddcx.h>

#include <avrt.h>
#include <d3d11_2.h>
#include <dxgi1_5.h>
#include <wrl.h>
// clang-format on

#include <memory>
#include <mutex>

#include "platform/WindowsVirtualDisplayProtocol.h"

namespace remote::idd {

class Direct3DDevice final {
  public:
    explicit Direct3DDevice(LUID adapterLuid) noexcept;
    HRESULT initialise() noexcept;

    LUID adapterLuid{};
    Microsoft::WRL::ComPtr<IDXGIFactory5> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
};

class SwapChainProcessor final {
  public:
    SwapChainProcessor(IDDCX_SWAPCHAIN swapChain, std::shared_ptr<Direct3DDevice> renderDevice,
                       HANDLE availableBufferEvent) noexcept;
    ~SwapChainProcessor();

    [[nodiscard]] bool started() const noexcept;

  private:
    static DWORD CALLBACK runThread(void *argument) noexcept;
    void run() noexcept;
    void drain() noexcept;

    IDDCX_SWAPCHAIN m_swapChain{};
    std::shared_ptr<Direct3DDevice> m_renderDevice;
    HANDLE m_availableBufferEvent{};
    HANDLE m_stopEvent{};
    HANDLE m_thread{};
};

class MonitorContext final {
  public:
    MonitorContext(IDDCX_MONITOR monitor, platform::WindowsVirtualDisplayModeWire mode) noexcept;
    ~MonitorContext();

    [[nodiscard]] platform::WindowsVirtualDisplayModeWire mode() const noexcept;
    NTSTATUS assignSwapChain(IDDCX_SWAPCHAIN swapChain, LUID renderAdapter,
                             HANDLE availableBufferEvent) noexcept;
    void unassignSwapChain() noexcept;

  private:
    IDDCX_MONITOR m_monitor{};
    platform::WindowsVirtualDisplayModeWire m_mode{};
    std::unique_ptr<SwapChainProcessor> m_processor;
};

class DeviceContext final {
  public:
    explicit DeviceContext(WDFDEVICE device) noexcept;
    ~DeviceContext();

    void initialiseAdapter() noexcept;
    void adapterInitialised(NTSTATUS status) noexcept;
    void queryCapabilities(platform::WindowsVirtualDisplayCapabilitiesWire &result) noexcept;
    NTSTATUS setMode(const platform::WindowsVirtualDisplaySetModeWire &request) noexcept;

  private:
    [[nodiscard]] bool
    supportedMode(const platform::WindowsVirtualDisplayModeWire &mode) const noexcept;
    NTSTATUS activateLocked(const platform::WindowsVirtualDisplayModeWire &mode) noexcept;
    void deactivateLocked() noexcept;

    WDFDEVICE m_device{};
    IDDCX_ADAPTER m_adapter{};
    IDDCX_MONITOR m_monitor{};
    platform::WindowsVirtualDisplayModeWire m_activeMode{};
    bool m_adapterReady = false;
    std::mutex m_mutex;
};

struct DeviceContextWrapper {
    DeviceContext *context = nullptr;
};

struct MonitorContextWrapper {
    MonitorContext *context = nullptr;
};

WDF_DECLARE_CONTEXT_TYPE(DeviceContextWrapper);
WDF_DECLARE_CONTEXT_TYPE(MonitorContextWrapper);

} // namespace remote::idd
