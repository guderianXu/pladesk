#include "agent/AgentScreenCapture.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QThread>

#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#if defined(Q_OS_WIN)
#include "host/WindowsSecureDesktopClient.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wtsapi32.h>

// MinGW's wtsapi32.h can lag the Windows SDK and omit WTSSessionInfoEx even
// though the runtime API has supported information class 25 since Windows 7.
// Only the documented fixed prefix is read; the system owns and sizes the
// returned buffer.
constexpr auto kWtsSessionInfoEx = static_cast<WTS_INFO_CLASS>(25);
constexpr LONG kWtsSessionStateLocked = 0;
struct WtsInfoExLevel1Prefix {
    ULONG sessionId;
    WTS_CONNECTSTATE_CLASS sessionState;
    LONG sessionFlags;
};
struct WtsInfoExPrefix {
    DWORD level;
    WtsInfoExLevel1Prefix level1;
};
#endif

namespace remote::agent {
namespace {

constexpr auto kUnsupportedPlatform = "Android 不支持作为桌面屏幕采集端。";
constexpr auto kNoGuiApplication = "桌面采集需要图形应用环境。";
constexpr auto kNotGuiThread = "桌面采集必须在图形主线程运行。";
constexpr auto kNoScreen = "请求的桌面屏幕不可用。";
constexpr auto kCaptureFailed = "Qt 兼容采集未返回画面。";
constexpr auto kInvalidImage = "桌面采集返回了无效画面。";
constexpr auto kImageTooLarge = "桌面画面超过安全编码尺寸限制。";
constexpr auto kPortalRequired = "Wayland 桌面采集需要系统门户授权。";
constexpr auto kLockedDesktop = "Windows 桌面已锁定。";
constexpr auto kSecureDesktop = "Windows 安全桌面当前处于活动状态。";
constexpr auto kDisconnectedDesktop = "Windows 用户会话已断开。";

#if defined(Q_OS_WIN)

template <typename T> void releaseCom(T *&value) {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

[[nodiscard]] QString normalizedDisplayName(QString name) {
    name = name.trimmed();
    if (name.startsWith(QStringLiteral("\\\\.\\")))
        name.remove(0, 4);
    return name.toUpper();
}

class DxgiDesktopDuplicator final {
  public:
    struct GrabResult {
        QPixmap pixmap;
        bool unchanged = false;
        bool permitsCompatibilityFallback = false;
    };

    ~DxgiDesktopDuplicator() {
        reset();
    }

    [[nodiscard]] GrabResult grab(QScreen *screen) {
        if (!screen)
            return {};

        const QString requestedName = normalizedDisplayName(screen->name());
        if (m_duplication && requestedName != m_displayName)
            reset();
        if (!m_duplication && !initialize(screen))
            return {{}, false, true};

        DXGI_OUTDUPL_FRAME_INFO frameInfo{};
        IDXGIResource *resource = nullptr;
        HRESULT result = m_duplication->AcquireNextFrame(
            AgentScreenCaptureDxgiPolicy::steadyStateAcquireTimeoutMs, &frameInfo, &resource);
        if (result == DXGI_ERROR_WAIT_TIMEOUT) {
            return {m_lastFrame.isNull() ? QPixmap() : QPixmap::fromImage(m_lastFrame),
                    !m_lastFrame.isNull(), m_lastFrame.isNull()};
        }
        if (result == DXGI_ERROR_ACCESS_LOST) {
            reset();
            // Recreate on the next capture tick.  A recursive retry can spin
            // forever while Windows is switching desktops or displays.
            return {{}, false, true};
        }
        if (FAILED(result) || !resource)
            return {{}, false, m_lastFrame.isNull()};

        // Desktop Duplication can wake for cursor-only activity.  Check its
        // frame metadata before copying GPU pixels back to the CPU; a prior
        // image remains valid when neither dirty nor move rectangles exist.
        const bool contentChanged = desktopContentChanged(frameInfo);
        if (!contentChanged && !m_lastFrame.isNull()) {
            resource->Release();
            m_duplication->ReleaseFrame();
            return {QPixmap::fromImage(m_lastFrame), true, false};
        }

        ID3D11Texture2D *desktop = nullptr;
        result = resource->QueryInterface(__uuidof(ID3D11Texture2D),
                                          reinterpret_cast<void **>(&desktop));
        resource->Release();
        if (FAILED(result) || !desktop) {
            m_duplication->ReleaseFrame();
            return {};
        }

        D3D11_TEXTURE2D_DESC description{};
        desktop->GetDesc(&description);
        if (!ensureStaging(description)) {
            desktop->Release();
            m_duplication->ReleaseFrame();
            return {};
        }
        m_context->CopyResource(m_staging, desktop);
        desktop->Release();

        D3D11_MAPPED_SUBRESOURCE mapped{};
        result = m_context->Map(m_staging, 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(result)) {
            m_duplication->ReleaseFrame();
            return {};
        }
        QImage image(static_cast<int>(description.Width), static_cast<int>(description.Height),
                     description.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                             description.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                         ? QImage::Format_RGBA8888
                         : QImage::Format_ARGB32);
        if (!image.isNull()) {
            const auto *source = static_cast<const unsigned char *>(mapped.pData);
            for (int row = 0; row < image.height(); ++row) {
                std::memcpy(image.scanLine(row),
                            source + static_cast<std::size_t>(row) * mapped.RowPitch,
                            static_cast<std::size_t>(image.width()) * 4);
            }
        }
        m_context->Unmap(m_staging, 0);
        m_duplication->ReleaseFrame();
        if (image.isNull())
            return {};
        image.setDevicePixelRatio(1.0);
        m_lastFrame = std::move(image);
        return {QPixmap::fromImage(m_lastFrame), false, false};
    }

  private:
    [[nodiscard]] bool desktopContentChanged(const DXGI_OUTDUPL_FRAME_INFO &frameInfo) {
        if (frameInfo.AccumulatedFrames == 0)
            return false;
        if (frameInfo.TotalMetadataBufferSize == 0)
            return frameInfo.LastPresentTime.QuadPart != 0;

        m_metadata.resize(frameInfo.TotalMetadataBufferSize);
        UINT moveBytes = 0;
        HRESULT result = m_duplication->GetFrameMoveRects(
            static_cast<UINT>(m_metadata.size()),
            reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT *>(m_metadata.data()), &moveBytes);
        if (FAILED(result) || moveBytes > m_metadata.size())
            return true; // A metadata-query failure must never hide a changed frame.
        UINT dirtyBytes = 0;
        result = m_duplication->GetFrameDirtyRects(
            static_cast<UINT>(m_metadata.size() - moveBytes),
            reinterpret_cast<RECT *>(m_metadata.data() + moveBytes), &dirtyBytes);
        if (FAILED(result))
            return true;
        return moveBytes != 0 || dirtyBytes != 0 || frameInfo.LastPresentTime.QuadPart != 0;
    }

    [[nodiscard]] bool initialize(QScreen *screen) {
        reset();
        const QString requestedName = normalizedDisplayName(screen->name());
        const int requestedIndex = QGuiApplication::screens().indexOf(screen);
        IDXGIFactory1 *factory = nullptr;
        HRESULT result =
            CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory));
        if (FAILED(result) || !factory)
            return false;

        IDXGIAdapter1 *fallbackAdapter = nullptr;
        IDXGIOutput *fallbackOutput = nullptr;
        IDXGIAdapter1 *selectedAdapter = nullptr;
        IDXGIOutput *selected = nullptr;
        int globalOutputIndex = 0;
        for (UINT adapterIndex = 0; !selected; ++adapterIndex) {
            IDXGIAdapter1 *adapter = nullptr;
            if (factory->EnumAdapters1(adapterIndex, &adapter) == DXGI_ERROR_NOT_FOUND)
                break;
            for (UINT outputIndex = 0;; ++outputIndex, ++globalOutputIndex) {
                IDXGIOutput *output = nullptr;
                if (adapter->EnumOutputs(outputIndex, &output) == DXGI_ERROR_NOT_FOUND)
                    break;
                DXGI_OUTPUT_DESC outputDescription{};
                if (SUCCEEDED(output->GetDesc(&outputDescription))) {
                    const QString outputName = normalizedDisplayName(
                        QString::fromWCharArray(outputDescription.DeviceName));
                    if (!requestedName.isEmpty() && outputName == requestedName) {
                        adapter->AddRef();
                        selectedAdapter = adapter;
                        selected = output;
                        break;
                    }
                    if (globalOutputIndex == requestedIndex && !fallbackOutput) {
                        adapter->AddRef();
                        fallbackAdapter = adapter;
                        fallbackOutput = output;
                        continue;
                    }
                }
                output->Release();
            }
            adapter->Release();
        }
        factory->Release();
        if (!selected) {
            selected = fallbackOutput;
            selectedAdapter = fallbackAdapter;
        } else {
            releaseCom(fallbackOutput);
            releaseCom(fallbackAdapter);
        }
        if (!selected || !selectedAdapter) {
            releaseCom(selected);
            releaseCom(selectedAdapter);
            reset();
            return false;
        }

        constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        D3D_FEATURE_LEVEL level{};
        result = D3D11CreateDevice(selectedAdapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags,
                                   nullptr, 0, D3D11_SDK_VERSION, &m_device, &level, &m_context);
        selectedAdapter->Release();
        if (FAILED(result) || !m_device || !m_context) {
            selected->Release();
            reset();
            return false;
        }
        IDXGIOutput1 *output1 = nullptr;
        result =
            selected->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void **>(&output1));
        selected->Release();
        if (FAILED(result) || !output1) {
            releaseCom(output1);
            reset();
            return false;
        }
        result = output1->DuplicateOutput(m_device, &m_duplication);
        output1->Release();
        if (FAILED(result) || !m_duplication) {
            reset();
            return false;
        }
        m_displayName = requestedName;
        return true;
    }

    [[nodiscard]] bool ensureStaging(const D3D11_TEXTURE2D_DESC &desktop) {
        const bool supported = desktop.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                               desktop.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                               desktop.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                               desktop.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        if (!supported)
            return false;
        if (m_staging && desktop.Width == m_width && desktop.Height == m_height &&
            desktop.Format == m_format)
            return true;
        releaseCom(m_staging);
        D3D11_TEXTURE2D_DESC staging = desktop;
        staging.BindFlags = 0;
        staging.MiscFlags = 0;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging.ArraySize = 1;
        staging.MipLevels = 1;
        staging.SampleDesc.Count = 1;
        staging.SampleDesc.Quality = 0;
        if (FAILED(m_device->CreateTexture2D(&staging, nullptr, &m_staging)) || !m_staging)
            return false;
        m_width = desktop.Width;
        m_height = desktop.Height;
        m_format = desktop.Format;
        return true;
    }

    void reset() {
        releaseCom(m_staging);
        releaseCom(m_duplication);
        releaseCom(m_context);
        releaseCom(m_device);
        m_width = 0;
        m_height = 0;
        m_format = DXGI_FORMAT_UNKNOWN;
        m_displayName.clear();
        m_lastFrame = {};
        m_metadata.clear();
    }

    ID3D11Device *m_device = nullptr;
    ID3D11DeviceContext *m_context = nullptr;
    IDXGIOutputDuplication *m_duplication = nullptr;
    ID3D11Texture2D *m_staging = nullptr;
    UINT m_width = 0;
    UINT m_height = 0;
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
    QString m_displayName;
    QImage m_lastFrame;
    std::vector<unsigned char> m_metadata;
};

#endif

class QtScreenCaptureSource final : public AgentScreenCaptureSource {
  public:
    [[nodiscard]] bool hasGuiApplication() const override {
        return qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr;
    }

    [[nodiscard]] bool isGuiThread() const override {
        const auto *application = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
        return application != nullptr && QThread::currentThread() == application->thread();
    }

    [[nodiscard]] QString platformName() const override {
        const auto *application = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
        return application == nullptr ? QString() : application->platformName();
    }

    [[nodiscard]] int screenCount() const override {
        return QGuiApplication::screens().size();
    }

    [[nodiscard]] QScreen *screenAt(int screenIndex) const override {
        const auto screens = QGuiApplication::screens();
        return screenIndex >= 0 && screenIndex < screens.size() ? screens.at(screenIndex) : nullptr;
    }

    [[nodiscard]] QPixmap grabDesktop(QScreen *screen) const override {
#if defined(Q_OS_ANDROID)
        Q_UNUSED(screen);
        return {};
#elif defined(Q_OS_WIN)
        m_lastCaptureUnchanged = false;
        if (screen != m_lastRequestedScreen) {
            m_lastRequestedScreen = screen;
            m_compatibilityFallbackFrame = {};
            m_fallbacksWithoutDxgiFrame = 0;
        }
        const DxgiDesktopDuplicator::GrabResult nativeCapture = m_dxgi.grab(screen);
        if (!nativeCapture.pixmap.isNull()) {
            m_lastCaptureUnchanged = nativeCapture.unchanged;
            m_compatibilityFallbackFrame = {};
            m_fallbacksWithoutDxgiFrame = 0;
            return nativeCapture.pixmap;
        }
        if (nativeCapture.permitsCompatibilityFallback && screen &&
            AgentScreenCaptureDxgiPolicy::shouldUseCompatibilityFallback(
                !m_compatibilityFallbackFrame.isNull(), m_fallbacksWithoutDxgiFrame)) {
            ++m_fallbacksWithoutDxgiFrame;
            m_compatibilityFallbackFrame = screen->grabWindow(0);
            return m_compatibilityFallbackFrame;
        }
        if (!m_compatibilityFallbackFrame.isNull()) {
            m_lastCaptureUnchanged = true;
            return m_compatibilityFallbackFrame;
        }
        return {};
#else
        return screen == nullptr ? QPixmap() : screen->grabWindow(0);
#endif
    }

    [[nodiscard]] AgentDesktopState desktopState() const override {
#if defined(Q_OS_WIN)
        DWORD sessionId = 0;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &sessionId))
            return AgentDesktopState::Unknown;

        bool connectionActive = true;
        LPWSTR stateBuffer = nullptr;
        DWORD stateBytes = 0;
        if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sessionId, WTSConnectState,
                                        &stateBuffer, &stateBytes)) {
            const auto connectionState =
                stateBytes >= sizeof(WTS_CONNECTSTATE_CLASS)
                    ? *reinterpret_cast<WTS_CONNECTSTATE_CLASS *>(stateBuffer)
                    : WTSInit;
            WTSFreeMemory(stateBuffer);
            connectionActive = connectionState == WTSActive;
        }

        bool sessionFlagKnown = false;
        bool sessionLocked = false;
        LPWSTR infoBuffer = nullptr;
        DWORD infoBytes = 0;
        if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sessionId, kWtsSessionInfoEx,
                                        &infoBuffer, &infoBytes)) {
            if (infoBytes >= sizeof(WtsInfoExPrefix)) {
                const auto *info = reinterpret_cast<const WtsInfoExPrefix *>(infoBuffer);
                if (info->level == 1) {
                    sessionFlagKnown = true;
                    sessionLocked = info->level1.sessionFlags == kWtsSessionStateLocked;
                }
            }
            WTSFreeMemory(infoBuffer);
        }

        HDESK inputDesktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
        if (!inputDesktop)
            return AgentWindowsDesktopStatePolicy::resolve(connectionActive, false, false,
                                                           sessionFlagKnown, sessionLocked);
        std::array<wchar_t, 128> name{};
        DWORD required = 0;
        const bool named =
            GetUserObjectInformationW(inputDesktop, UOI_NAME, name.data(),
                                      static_cast<DWORD>(name.size() * sizeof(wchar_t)),
                                      &required) != FALSE;
        CloseDesktop(inputDesktop);
        if (!named)
            return AgentWindowsDesktopStatePolicy::resolve(connectionActive, false, false,
                                                           sessionFlagKnown, sessionLocked);
        return AgentWindowsDesktopStatePolicy::resolve(connectionActive, true,
                                                       _wcsicmp(name.data(), L"Default") == 0,
                                                       sessionFlagKnown, sessionLocked);
#else
        return AgentDesktopState::Interactive;
#endif
    }

    [[nodiscard]] QImage secureDesktopImage() const override {
#if defined(Q_OS_WIN)
        return remote::host::WindowsSecureDesktopClient::instance().latestFrame();
#else
        return {};
#endif
    }

    [[nodiscard]] bool lastCaptureUnchanged() const override {
#if defined(Q_OS_WIN)
        return m_lastCaptureUnchanged;
#else
        return false;
#endif
    }

  private:
#if defined(Q_OS_WIN)
    mutable DxgiDesktopDuplicator m_dxgi;
    mutable bool m_lastCaptureUnchanged = false;
    mutable QScreen *m_lastRequestedScreen = nullptr;
    mutable QPixmap m_compatibilityFallbackFrame;
    mutable unsigned int m_fallbacksWithoutDxgiFrame = 0;
#endif
};

[[nodiscard]] bool isWaylandPlatform(const QString &platformName) {
    return platformName.startsWith(QStringLiteral("wayland"), Qt::CaseInsensitive);
}

[[nodiscard]] AgentScreenCaptureCapability capabilityFor(const AgentScreenCaptureSource &source) {
    return isWaylandPlatform(source.platformName())
               ? AgentScreenCaptureCapability::PortalBackendRequired
               : AgentScreenCaptureCapability::CompatibilityCapture;
}

[[nodiscard]] AgentScreenCaptureResult
failure(AgentScreenCaptureStatus status, AgentScreenCaptureCapability capability, const char *error,
        AgentDesktopState desktopState = AgentDesktopState::Unknown) {
    // These diagnostic constants are UTF-8 source literals.  Treating them as
    // Latin-1 preserves each byte as a separate code point and produces the
    // characteristic "\u00e6\u00a1..." mojibake in both the UI and exported
    // diagnostics.
    return {status, capability, {}, QString::fromUtf8(error), desktopState};
}

} // namespace

QString agentDesktopStateToken(const AgentDesktopState state) {
    switch (state) {
    case AgentDesktopState::Interactive:
        return QStringLiteral("interactive");
    case AgentDesktopState::Locked:
        return QStringLiteral("locked");
    case AgentDesktopState::SecureDesktop:
        return QStringLiteral("secure-desktop");
    case AgentDesktopState::Disconnected:
        return QStringLiteral("disconnected");
    case AgentDesktopState::Unknown:
        return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

AgentScreenCapture::AgentScreenCapture(std::shared_ptr<const AgentScreenCaptureSource> source)
    : AgentScreenCapture(std::move(source), Limits{}) {}

AgentScreenCapture::AgentScreenCapture(std::shared_ptr<const AgentScreenCaptureSource> source,
                                       Limits limits)
    : m_source(std::move(source)), m_limits(limits) {
    if (!m_source)
        m_source = std::make_shared<QtScreenCaptureSource>();
}

AgentScreenCaptureResult AgentScreenCapture::capture(int screenIndex) const {
#if defined(Q_OS_ANDROID)
    Q_UNUSED(screenIndex);
    return failure(AgentScreenCaptureStatus::UnsupportedPlatform,
                   AgentScreenCaptureCapability::Unsupported, kUnsupportedPlatform);
#else
    const auto capability = capabilityFor(*m_source);
    if (!m_source->hasGuiApplication())
        return failure(AgentScreenCaptureStatus::NoGuiApplication, capability, kNoGuiApplication);
    if (!m_source->isGuiThread())
        return failure(AgentScreenCaptureStatus::NotGuiThread, capability, kNotGuiThread);
    const AgentDesktopState desktopState = m_source->desktopState();
    if (desktopState == AgentDesktopState::Locked ||
        desktopState == AgentDesktopState::SecureDesktop) {
        QImage image = m_source->secureDesktopImage();
        const qint64 width = image.width();
        const qint64 height = image.height();
        if (image.isNull())
            return failure(AgentScreenCaptureStatus::DesktopUnavailable, capability,
                           desktopState == AgentDesktopState::Locked ? kLockedDesktop
                                                                     : kSecureDesktop,
                           desktopState);
        const qint64 maximumDimension = m_limits.maximumDimension;
        const qint64 maximumPixels = m_limits.maximumPixels;
        if (width <= 0 || height <= 0)
            return failure(AgentScreenCaptureStatus::InvalidImage, capability, kInvalidImage,
                           desktopState);
        if (maximumDimension <= 0 || maximumPixels <= 0 || width > maximumDimension ||
            height > maximumDimension || width > maximumPixels / height)
            return failure(AgentScreenCaptureStatus::ImageTooLarge, capability, kImageTooLarge,
                           desktopState);
        image.setDevicePixelRatio(1.0);
        if (!AgentScreenCapturePixelPolicy::canEncodeWithoutNormalization(image.format()))
            image = image.convertToFormat(QImage::Format_RGBA8888);
        if (image.isNull())
            return failure(AgentScreenCaptureStatus::InvalidImage, capability, kInvalidImage,
                           desktopState);
        return {AgentScreenCaptureStatus::Success,
                capability,
                std::move(image),
                {},
                desktopState,
                false};
    }
    if (desktopState == AgentDesktopState::Disconnected)
        return failure(AgentScreenCaptureStatus::DesktopUnavailable, capability,
                       kDisconnectedDesktop, desktopState);
    if (screenIndex < 0 || screenIndex >= m_source->screenCount())
        return failure(AgentScreenCaptureStatus::NoScreen, capability, kNoScreen);

    QScreen *const screen = m_source->screenAt(screenIndex);
    if (screen == nullptr)
        return failure(AgentScreenCaptureStatus::NoScreen, capability, kNoScreen);

    QImage image;
    const bool capturedNativeImage = m_source->grabDesktopImage(screen, &image);
    if (!capturedNativeImage) {
        const QPixmap pixmap = m_source->grabDesktop(screen);
        if (pixmap.isNull()) {
            if (capability == AgentScreenCaptureCapability::PortalBackendRequired)
                return failure(AgentScreenCaptureStatus::PortalBackendRequired, capability,
                               kPortalRequired);
            return failure(AgentScreenCaptureStatus::CaptureFailed, capability, kCaptureFailed);
        }
        image = m_source->desktopImage(pixmap);
    }
    const qint64 width = image.width();
    const qint64 height = image.height();
    if (image.isNull()) {
        if (capability == AgentScreenCaptureCapability::PortalBackendRequired)
            return failure(AgentScreenCaptureStatus::PortalBackendRequired, capability,
                           kPortalRequired);
        // A non-null QPixmap or a source that explicitly selected the native
        // image path did capture a frame.  A null conversion/result is data
        // corruption, not the same condition as an unavailable capture API.
        return failure(AgentScreenCaptureStatus::InvalidImage, capability, kInvalidImage);
    }
    if (width <= 0 || height <= 0)
        return failure(AgentScreenCaptureStatus::InvalidImage, capability, kInvalidImage);

    const qint64 maximumDimension = m_limits.maximumDimension;
    const qint64 maximumPixels = m_limits.maximumPixels;
    if (maximumDimension <= 0 || maximumPixels <= 0 || width > maximumDimension ||
        height > maximumDimension || width > maximumPixels / height) {
        return failure(AgentScreenCaptureStatus::ImageTooLarge, capability, kImageTooLarge);
    }

    image.setDevicePixelRatio(1.0);
    // Compatibility QPixmap capture keeps the historical normalized contract.
    // Native DXGI/Portal frames retain their directly encodable 32-bit layout,
    // avoiding an otherwise redundant full-frame BGRA/RGBx -> RGBA copy.
    if (!capturedNativeImage ||
        !AgentScreenCapturePixelPolicy::canEncodeWithoutNormalization(image.format()))
        image = image.convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull())
        return failure(AgentScreenCaptureStatus::InvalidImage, capability, kInvalidImage);

    return {AgentScreenCaptureStatus::Success, capability, std::move(image), {}, desktopState,
            m_source->lastCaptureUnchanged()};
#endif
}

} // namespace remote::agent
