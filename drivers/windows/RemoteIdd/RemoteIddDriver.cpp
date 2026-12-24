// The IddCx lifecycle and swap-chain loop are derived from Microsoft's
// MIT-licensed Windows-driver-samples/video/IndirectDisplay sample.

#include "RemoteIddDriver.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <new>

using Microsoft::WRL::ComPtr;
using remote::platform::WindowsVirtualDisplayCapabilitiesWire;
using remote::platform::WindowsVirtualDisplayModeWire;
using remote::platform::WindowsVirtualDisplaySetModeWire;

namespace remote::idd {
namespace {

constexpr GUID RemoteVirtualDisplayInterface = {
    0x9f7de716, 0x748a, 0x4df7, {0x8a, 0x11, 0x3a, 0x5d, 0xe2, 0xa9, 0x84, 0x75}};
constexpr GUID RemoteVirtualMonitorContainer = {
    0x3f8eb7be, 0x90df, 0x4e9c, {0x93, 0x71, 0x9e, 0x6b, 0x14, 0x21, 0x58, 0x04}};

constexpr ULONG QueryCapabilities =
    CTL_CODE(platform::WindowsVirtualDisplayDeviceType,
             platform::WindowsVirtualDisplayQueryFunction, METHOD_BUFFERED, FILE_READ_DATA);
constexpr ULONG SetMode = CTL_CODE(platform::WindowsVirtualDisplayDeviceType,
                                   platform::WindowsVirtualDisplaySetModeFunction, METHOD_BUFFERED,
                                   FILE_READ_DATA | FILE_WRITE_DATA);

constexpr std::array<WindowsVirtualDisplayModeWire, 9> SupportedModes = {{
    {1280, 720, 60, 100},
    {1600, 900, 60, 100},
    {1920, 1080, 60, 100},
    {1920, 1080, 90, 100},
    {1920, 1080, 120, 100},
    {2560, 1440, 60, 100},
    {2560, 1440, 90, 100},
    {2560, 1440, 120, 100},
    {3840, 2160, 60, 100},
}};

void fillSignalInfo(DISPLAYCONFIG_VIDEO_SIGNAL_INFO &signal, const UINT width, const UINT height,
                    const UINT refreshHz, const bool monitorMode) noexcept {
    signal.totalSize.cx = signal.activeSize.cx = width;
    signal.totalSize.cy = signal.activeSize.cy = height;
    signal.AdditionalSignalInfo.vSyncFreqDivider = monitorMode ? 0 : 1;
    signal.AdditionalSignalInfo.videoStandard = 255;
    signal.vSyncFreq.Numerator = refreshHz;
    signal.vSyncFreq.Denominator = 1;
    signal.hSyncFreq.Numerator = refreshHz * height;
    signal.hSyncFreq.Denominator = 1;
    signal.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
    signal.pixelRate = static_cast<UINT64>(refreshHz) * width * height;
}

IDDCX_MONITOR_MODE monitorMode(const WindowsVirtualDisplayModeWire mode) noexcept {
    IDDCX_MONITOR_MODE result{};
    result.Size = sizeof(result);
    result.Origin = IDDCX_MONITOR_MODE_ORIGIN_DRIVER;
    fillSignalInfo(result.MonitorVideoSignalInfo, mode.width, mode.height, mode.refreshHz, true);
    return result;
}

IDDCX_TARGET_MODE targetMode(const WindowsVirtualDisplayModeWire mode) noexcept {
    IDDCX_TARGET_MODE result{};
    result.Size = sizeof(result);
    fillSignalInfo(result.TargetVideoSignalInfo.targetVideoSignalInfo, mode.width, mode.height,
                   mode.refreshHz, false);
    return result;
}

void cleanupDevice(WDFOBJECT object) noexcept {
    auto *wrapper = WdfObjectGet_DeviceContextWrapper(object);
    delete wrapper->context;
    wrapper->context = nullptr;
}

void cleanupMonitor(WDFOBJECT object) noexcept {
    auto *wrapper = WdfObjectGet_MonitorContextWrapper(object);
    delete wrapper->context;
    wrapper->context = nullptr;
}

} // namespace

extern "C" DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD RemoteIddDeviceAdd;
EVT_WDF_DEVICE_D0_ENTRY RemoteIddDeviceD0Entry;
EVT_IDD_CX_DEVICE_IO_CONTROL RemoteIddDeviceIoControl;
EVT_IDD_CX_ADAPTER_INIT_FINISHED RemoteIddAdapterInitFinished;
EVT_IDD_CX_ADAPTER_COMMIT_MODES RemoteIddAdapterCommitModes;
EVT_IDD_CX_PARSE_MONITOR_DESCRIPTION RemoteIddParseMonitorDescription;
EVT_IDD_CX_MONITOR_GET_DEFAULT_DESCRIPTION_MODES RemoteIddGetDefaultModes;
EVT_IDD_CX_MONITOR_QUERY_TARGET_MODES RemoteIddQueryTargetModes;
EVT_IDD_CX_MONITOR_ASSIGN_SWAPCHAIN RemoteIddAssignSwapChain;
EVT_IDD_CX_MONITOR_UNASSIGN_SWAPCHAIN RemoteIddUnassignSwapChain;

extern "C" BOOL WINAPI DllMain(HINSTANCE, UINT, void *) {
    return TRUE;
}

_Use_decl_annotations_ extern "C" NTSTATUS DriverEntry(PDRIVER_OBJECT driverObject,
                                                       PUNICODE_STRING registryPath) {
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, RemoteIddDeviceAdd);
    return WdfDriverCreate(driverObject, registryPath, &attributes, &config, WDF_NO_HANDLE);
}

_Use_decl_annotations_ NTSTATUS RemoteIddDeviceAdd(WDFDRIVER, PWDFDEVICE_INIT deviceInit) {
    WDF_PNPPOWER_EVENT_CALLBACKS power;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDeviceD0Entry = RemoteIddDeviceD0Entry;
    WdfDeviceInitSetPnpPowerEventCallbacks(deviceInit, &power);

    IDD_CX_CLIENT_CONFIG iddConfig;
    IDD_CX_CLIENT_CONFIG_INIT(&iddConfig);
    iddConfig.EvtIddCxDeviceIoControl = RemoteIddDeviceIoControl;
    iddConfig.EvtIddCxAdapterInitFinished = RemoteIddAdapterInitFinished;
    iddConfig.EvtIddCxAdapterCommitModes = RemoteIddAdapterCommitModes;
    iddConfig.EvtIddCxParseMonitorDescription = RemoteIddParseMonitorDescription;
    iddConfig.EvtIddCxMonitorGetDefaultDescriptionModes = RemoteIddGetDefaultModes;
    iddConfig.EvtIddCxMonitorQueryTargetModes = RemoteIddQueryTargetModes;
    iddConfig.EvtIddCxMonitorAssignSwapChain = RemoteIddAssignSwapChain;
    iddConfig.EvtIddCxMonitorUnassignSwapChain = RemoteIddUnassignSwapChain;
    NTSTATUS status = IddCxDeviceInitConfig(deviceInit, &iddConfig);
    if (!NT_SUCCESS(status))
        return status;

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DeviceContextWrapper);
    attributes.EvtCleanupCallback = cleanupDevice;
    WDFDEVICE device{};
    status = WdfDeviceCreate(&deviceInit, &attributes, &device);
    if (!NT_SUCCESS(status))
        return status;
    status = WdfDeviceCreateDeviceInterface(device, &RemoteVirtualDisplayInterface, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    status = IddCxDeviceInitialize(device);
    if (!NT_SUCCESS(status))
        return status;

    auto *wrapper = WdfObjectGet_DeviceContextWrapper(device);
    wrapper->context = new (std::nothrow) DeviceContext(device);
    return wrapper->context ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

_Use_decl_annotations_ NTSTATUS RemoteIddDeviceD0Entry(WDFDEVICE device, WDF_POWER_DEVICE_STATE) {
    auto *wrapper = WdfObjectGet_DeviceContextWrapper(device);
    if (!wrapper || !wrapper->context)
        return STATUS_DEVICE_NOT_READY;
    wrapper->context->initialiseAdapter();
    return STATUS_SUCCESS;
}

_Use_decl_annotations_ void RemoteIddDeviceIoControl(WDFDEVICE device, WDFREQUEST request,
                                                     size_t outputLength, size_t inputLength,
                                                     ULONG controlCode) {
    auto *wrapper = WdfObjectGet_DeviceContextWrapper(device);
    if (!wrapper || !wrapper->context) {
        WdfRequestComplete(request, STATUS_DEVICE_NOT_READY);
        return;
    }

    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR information = 0;
    if (controlCode == QueryCapabilities) {
        WindowsVirtualDisplayCapabilitiesWire *output = nullptr;
        if (outputLength < sizeof(*output)) {
            status = STATUS_BUFFER_TOO_SMALL;
        } else {
            status = WdfRequestRetrieveOutputBuffer(request, sizeof(*output),
                                                    reinterpret_cast<void **>(&output), nullptr);
            if (NT_SUCCESS(status)) {
                wrapper->context->queryCapabilities(*output);
                information = sizeof(*output);
            }
        }
    } else if (controlCode == SetMode) {
        WindowsVirtualDisplaySetModeWire *input = nullptr;
        if (inputLength != sizeof(*input)) {
            status = STATUS_INFO_LENGTH_MISMATCH;
        } else {
            status = WdfRequestRetrieveInputBuffer(request, sizeof(*input),
                                                   reinterpret_cast<void **>(&input), nullptr);
            if (NT_SUCCESS(status))
                status = wrapper->context->setMode(*input);
        }
    }
    WdfRequestCompleteWithInformation(request, status, information);
}

Direct3DDevice::Direct3DDevice(const LUID value) noexcept : adapterLuid(value) {}

HRESULT Direct3DDevice::initialise() noexcept {
    HRESULT result = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
    if (FAILED(result))
        return result;
    result = factory->EnumAdapterByLuid(adapterLuid, IID_PPV_ARGS(&adapter));
    if (FAILED(result))
        return result;
    return D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                             D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                             &device, nullptr, &context);
}

SwapChainProcessor::SwapChainProcessor(const IDDCX_SWAPCHAIN swapChain,
                                       std::shared_ptr<Direct3DDevice> renderDevice,
                                       const HANDLE availableBufferEvent) noexcept
    : m_swapChain(swapChain), m_renderDevice(std::move(renderDevice)),
      m_availableBufferEvent(availableBufferEvent),
      m_stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    if (m_stopEvent)
        m_thread = CreateThread(nullptr, 0, runThread, this, 0, nullptr);
}

SwapChainProcessor::~SwapChainProcessor() {
    if (m_stopEvent)
        SetEvent(m_stopEvent);
    if (m_thread) {
        // The worker owns `this` until it exits. A bounded wait followed by
        // closing the handle would create a use-after-free under GPU stalls.
        WaitForSingleObject(m_thread, INFINITE);
        CloseHandle(m_thread);
    }
    if (m_stopEvent)
        CloseHandle(m_stopEvent);
}

bool SwapChainProcessor::started() const noexcept {
    return m_thread != nullptr;
}

DWORD CALLBACK SwapChainProcessor::runThread(void *argument) noexcept {
    static_cast<SwapChainProcessor *>(argument)->run();
    return 0;
}

void SwapChainProcessor::run() noexcept {
    DWORD taskIndex = 0;
    HANDLE avTask = AvSetMmThreadCharacteristicsW(L"Distribution", &taskIndex);
    drain();
    WdfObjectDelete(m_swapChain);
    m_swapChain = nullptr;
    if (avTask)
        AvRevertMmThreadCharacteristics(avTask);
}

void SwapChainProcessor::drain() noexcept {
    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(m_renderDevice->device.As(&dxgiDevice)))
        return;
    IDARG_IN_SWAPCHAINSETDEVICE setDevice{};
    setDevice.pDevice = dxgiDevice.Get();
    if (FAILED(IddCxSwapChainSetDevice(m_swapChain, &setDevice)))
        return;

    for (;;) {
        IDARG_OUT_RELEASEANDACQUIREBUFFER buffer{};
        HRESULT result = IddCxSwapChainReleaseAndAcquireBuffer(m_swapChain, &buffer);
        if (result == E_PENDING) {
            const HANDLE events[] = {m_availableBufferEvent, m_stopEvent};
            const DWORD wait = WaitForMultipleObjects(2, events, FALSE, 16);
            if (wait == WAIT_OBJECT_0 || wait == WAIT_TIMEOUT)
                continue;
            break;
        }
        if (FAILED(result))
            break;
        ComPtr<IDXGIResource> surface;
        surface.Attach(buffer.MetaData.pSurface);
        surface.Reset();
        if (FAILED(IddCxSwapChainFinishedProcessingFrame(m_swapChain)))
            break;
    }
}

MonitorContext::MonitorContext(const IDDCX_MONITOR monitor,
                               const WindowsVirtualDisplayModeWire mode) noexcept
    : m_monitor(monitor), m_mode(mode) {}

MonitorContext::~MonitorContext() {
    unassignSwapChain();
}

WindowsVirtualDisplayModeWire MonitorContext::mode() const noexcept {
    return m_mode;
}

NTSTATUS MonitorContext::assignSwapChain(const IDDCX_SWAPCHAIN swapChain, const LUID renderAdapter,
                                         const HANDLE availableBufferEvent) noexcept {
    unassignSwapChain();
    try {
        auto renderDevice = std::make_shared<Direct3DDevice>(renderAdapter);
        if (FAILED(renderDevice->initialise())) {
            WdfObjectDelete(swapChain);
            return STATUS_GRAPHICS_DRIVER_MISMATCH;
        }
        m_processor = std::make_unique<SwapChainProcessor>(swapChain, std::move(renderDevice),
                                                           availableBufferEvent);
    } catch (const std::bad_alloc &) {
        WdfObjectDelete(swapChain);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!m_processor->started()) {
        m_processor.reset();
        WdfObjectDelete(swapChain);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

void MonitorContext::unassignSwapChain() noexcept {
    m_processor.reset();
}

DeviceContext::DeviceContext(const WDFDEVICE device) noexcept : m_device(device) {}

DeviceContext::~DeviceContext() {
    std::lock_guard lock(m_mutex);
    // PnP removal destroys the adapter and its monitor children. Calling
    // Departure here would race IddCx teardown; explicit IOCTL deactivation is
    // handled by deactivateLocked while the stack is live.
    m_monitor = nullptr;
    m_adapter = nullptr;
    m_adapterReady = false;
}

void DeviceContext::initialiseAdapter() noexcept {
    IDDCX_ADAPTER_CAPS capabilities{};
    capabilities.Size = sizeof(capabilities);
    capabilities.MaxMonitorsSupported = 1;
    capabilities.EndPointDiagnostics.Size = sizeof(capabilities.EndPointDiagnostics);
    capabilities.EndPointDiagnostics.GammaSupport = IDDCX_FEATURE_IMPLEMENTATION_NONE;
    capabilities.EndPointDiagnostics.TransmissionType = IDDCX_TRANSMISSION_TYPE_WIRED_OTHER;
    capabilities.EndPointDiagnostics.pEndPointFriendlyName = L"PlaDesk Virtual Display";
    capabilities.EndPointDiagnostics.pEndPointManufacturerName = L"PlaDesk";
    capabilities.EndPointDiagnostics.pEndPointModelName = L"RMVD0001";
    IDDCX_ENDPOINT_VERSION version{};
    version.Size = sizeof(version);
    version.MajorVer = 1;
    capabilities.EndPointDiagnostics.pFirmwareVersion = &version;
    capabilities.EndPointDiagnostics.pHardwareVersion = &version;

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DeviceContextWrapper);
    IDARG_IN_ADAPTER_INIT input{};
    input.WdfDevice = m_device;
    input.pCaps = &capabilities;
    input.ObjectAttributes = &attributes;
    IDARG_OUT_ADAPTER_INIT output{};
    const NTSTATUS status = IddCxAdapterInitAsync(&input, &output);
    if (!NT_SUCCESS(status))
        return;
    std::lock_guard lock(m_mutex);
    m_adapter = output.AdapterObject;
    WdfObjectGet_DeviceContextWrapper(m_adapter)->context = this;
}

void DeviceContext::adapterInitialised(const NTSTATUS status) noexcept {
    std::lock_guard lock(m_mutex);
    m_adapterReady = NT_SUCCESS(status);
}

void DeviceContext::queryCapabilities(WindowsVirtualDisplayCapabilitiesWire &result) noexcept {
    std::lock_guard lock(m_mutex);
    result = {};
    result.magic = platform::WindowsVirtualDisplayMagic;
    result.version = platform::WindowsVirtualDisplayProtocolVersion;
    result.modeCount = static_cast<std::uint32_t>(SupportedModes.size());
    result.active = m_monitor ? 1U : 0U;
    result.activeMode = m_activeMode;
    std::copy(SupportedModes.begin(), SupportedModes.end(), result.modes.begin());
}

bool DeviceContext::supportedMode(const WindowsVirtualDisplayModeWire &mode) const noexcept {
    return std::find(SupportedModes.begin(), SupportedModes.end(), mode) != SupportedModes.end();
}

NTSTATUS DeviceContext::setMode(const WindowsVirtualDisplaySetModeWire &request) noexcept {
    if (request.magic != platform::WindowsVirtualDisplayMagic ||
        request.version != platform::WindowsVirtualDisplayProtocolVersion || request.enabled > 1)
        return STATUS_INVALID_PARAMETER;
    std::lock_guard lock(m_mutex);
    if (request.enabled == 0) {
        deactivateLocked();
        return STATUS_SUCCESS;
    }
    if (!supportedMode(request.mode))
        return STATUS_NOT_SUPPORTED;
    if (!m_adapterReady || !m_adapter)
        return STATUS_DEVICE_NOT_READY;
    if (m_monitor && m_activeMode == request.mode)
        return STATUS_SUCCESS;
    deactivateLocked();
    return activateLocked(request.mode);
}

NTSTATUS DeviceContext::activateLocked(const WindowsVirtualDisplayModeWire &mode) noexcept {
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, MonitorContextWrapper);
    attributes.EvtCleanupCallback = cleanupMonitor;
    IDDCX_MONITOR_INFO monitorInfo{};
    monitorInfo.Size = sizeof(monitorInfo);
    monitorInfo.MonitorType = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_WIRED;
    monitorInfo.ConnectorIndex = 0;
    monitorInfo.MonitorContainerId = RemoteVirtualMonitorContainer;
    monitorInfo.MonitorDescription.Size = sizeof(monitorInfo.MonitorDescription);
    monitorInfo.MonitorDescription.Type = IDDCX_MONITOR_DESCRIPTION_TYPE_EDID;
    monitorInfo.MonitorDescription.DataSize = 0;
    monitorInfo.MonitorDescription.pData = nullptr;

    IDARG_IN_MONITORCREATE input{};
    input.ObjectAttributes = &attributes;
    input.pMonitorInfo = &monitorInfo;
    IDARG_OUT_MONITORCREATE output{};
    NTSTATUS status = IddCxMonitorCreate(m_adapter, &input, &output);
    if (!NT_SUCCESS(status))
        return status;
    auto *wrapper = WdfObjectGet_MonitorContextWrapper(output.MonitorObject);
    wrapper->context = new (std::nothrow) MonitorContext(output.MonitorObject, mode);
    if (!wrapper->context) {
        WdfObjectDelete(output.MonitorObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    IDARG_OUT_MONITORARRIVAL arrival{};
    status = IddCxMonitorArrival(output.MonitorObject, &arrival);
    if (!NT_SUCCESS(status)) {
        WdfObjectDelete(output.MonitorObject);
        return status;
    }
    m_monitor = output.MonitorObject;
    m_activeMode = mode;
    return STATUS_SUCCESS;
}

void DeviceContext::deactivateLocked() noexcept {
    if (!m_monitor)
        return;
    auto *wrapper = WdfObjectGet_MonitorContextWrapper(m_monitor);
    if (wrapper && wrapper->context)
        wrapper->context->unassignSwapChain();
    // IddCxMonitorDeparture destroys the monitor object and invokes its WDF
    // cleanup callback. The handle must not be deleted or touched afterwards.
    static_cast<void>(IddCxMonitorDeparture(m_monitor));
    m_monitor = nullptr;
    m_activeMode = {};
}

_Use_decl_annotations_ NTSTATUS
RemoteIddAdapterInitFinished(IDDCX_ADAPTER adapter, const IDARG_IN_ADAPTER_INIT_FINISHED *input) {
    auto *wrapper = WdfObjectGet_DeviceContextWrapper(adapter);
    if (wrapper && wrapper->context)
        wrapper->context->adapterInitialised(input->AdapterInitStatus);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_ NTSTATUS RemoteIddAdapterCommitModes(IDDCX_ADAPTER,
                                                            const IDARG_IN_COMMITMODES *) {
    return STATUS_SUCCESS;
}

_Use_decl_annotations_ NTSTATUS RemoteIddParseMonitorDescription(
    const IDARG_IN_PARSEMONITORDESCRIPTION *, IDARG_OUT_PARSEMONITORDESCRIPTION *) {
    return STATUS_INVALID_PARAMETER;
}

_Use_decl_annotations_ NTSTATUS
RemoteIddGetDefaultModes(IDDCX_MONITOR monitor, const IDARG_IN_GETDEFAULTDESCRIPTIONMODES *input,
                         IDARG_OUT_GETDEFAULTDESCRIPTIONMODES *output) {
    auto *wrapper = WdfObjectGet_MonitorContextWrapper(monitor);
    if (!wrapper || !wrapper->context)
        return STATUS_DEVICE_NOT_READY;
    output->DefaultMonitorModeBufferOutputCount = 1;
    output->PreferredMonitorModeIdx = 0;
    if (input->DefaultMonitorModeBufferInputCount == 0)
        return STATUS_SUCCESS;
    if (input->DefaultMonitorModeBufferInputCount < 1)
        return STATUS_BUFFER_TOO_SMALL;
    input->pDefaultMonitorModes[0] = monitorMode(wrapper->context->mode());
    return STATUS_SUCCESS;
}

_Use_decl_annotations_ NTSTATUS RemoteIddQueryTargetModes(IDDCX_MONITOR monitor,
                                                          const IDARG_IN_QUERYTARGETMODES *input,
                                                          IDARG_OUT_QUERYTARGETMODES *output) {
    auto *wrapper = WdfObjectGet_MonitorContextWrapper(monitor);
    if (!wrapper || !wrapper->context)
        return STATUS_DEVICE_NOT_READY;
    output->TargetModeBufferOutputCount = 1;
    if (input->TargetModeBufferInputCount == 0)
        return STATUS_SUCCESS;
    if (input->TargetModeBufferInputCount < 1)
        return STATUS_BUFFER_TOO_SMALL;
    input->pTargetModes[0] = targetMode(wrapper->context->mode());
    return STATUS_SUCCESS;
}

_Use_decl_annotations_ NTSTATUS RemoteIddAssignSwapChain(IDDCX_MONITOR monitor,
                                                         const IDARG_IN_SETSWAPCHAIN *input) {
    auto *wrapper = WdfObjectGet_MonitorContextWrapper(monitor);
    if (!wrapper || !wrapper->context) {
        WdfObjectDelete(input->hSwapChain);
        return STATUS_DEVICE_NOT_READY;
    }
    return wrapper->context->assignSwapChain(input->hSwapChain, input->RenderAdapterLuid,
                                             input->hNextSurfaceAvailable);
}

_Use_decl_annotations_ NTSTATUS RemoteIddUnassignSwapChain(IDDCX_MONITOR monitor) {
    auto *wrapper = WdfObjectGet_MonitorContextWrapper(monitor);
    if (wrapper && wrapper->context)
        wrapper->context->unassignSwapChain();
    return STATUS_SUCCESS;
}

} // namespace remote::idd
