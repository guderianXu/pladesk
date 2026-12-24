#pragma once

#include <QImage>
#include <QPixmap>
#include <QString>

#include <memory>

class QScreen;

namespace remote::agent {

enum class AgentScreenCaptureStatus {
    Success,
    UnsupportedPlatform,
    NoGuiApplication,
    NotGuiThread,
    NoScreen,
    CaptureFailed,
    InvalidImage,
    ImageTooLarge,
    PortalBackendRequired,
    DesktopUnavailable,
};

enum class AgentDesktopState {
    Unknown,
    Interactive,
    Locked,
    SecureDesktop,
    Disconnected,
};

[[nodiscard]] QString agentDesktopStateToken(AgentDesktopState state);

enum class AgentScreenCaptureCapability {
    CompatibilityCapture,
    PortalBackendRequired,
    Unsupported,
};

// Policy shared with tests so the GUI-thread latency and first-frame fallback
// contract stay explicit on platforms where DXGI itself is not available.
struct AgentScreenCaptureDxgiPolicy final {
    // Desktop Duplication returns immediately in the regular sampling path.
    // A 60 FPS stream has only 16 ms per GUI-thread callback, so any positive
    // wait here risks delaying subsequent timer callbacks.
    static constexpr unsigned int steadyStateAcquireTimeoutMs = 0;
    static constexpr unsigned int maximumCompatibilityFallbacksWithoutDxgiFrame = 1;

    [[nodiscard]] static constexpr bool
    shouldUseCompatibilityFallback(bool hasCachedFrame,
                                   unsigned int fallbacksWithoutDxgiFrame) noexcept {
        return !hasCachedFrame &&
               fallbacksWithoutDxgiFrame < maximumCompatibilityFallbacksWithoutDxgiFrame;
    }
};

// Native capture backends commonly deliver one of these byte-aligned 32-bit
// layouts.  Keeping the layout intact lets FFmpeg perform the only required
// colour conversion while producing NV12, instead of first copying the whole
// desktop merely to reorder RGBA/BGRA bytes.
struct AgentScreenCapturePixelPolicy final {
    [[nodiscard]] static constexpr bool canEncodeWithoutNormalization(
        const QImage::Format format) noexcept {
        return format == QImage::Format_RGBA8888 || format == QImage::Format_RGBX8888 ||
               format == QImage::Format_ARGB32 || format == QImage::Format_RGB32;
    }
};

// Windows can briefly report a stale WTS lock flag during RDP attachment and
// desktop transitions. The input desktop is the desktop Windows is actually
// presenting and routing input to, so a positively identified Default desktop
// takes precedence over the session flag. This policy is platform-free so the
// precedence remains covered by regression tests.
struct AgentWindowsDesktopStatePolicy final {
    [[nodiscard]] static constexpr AgentDesktopState
    resolve(bool connectionActive, bool inputDesktopKnown, bool inputDesktopDefault,
            bool sessionFlagKnown, bool sessionLocked) noexcept {
        if (!connectionActive)
            return AgentDesktopState::Disconnected;
        if (inputDesktopKnown)
            return inputDesktopDefault ? AgentDesktopState::Interactive
                                       : AgentDesktopState::SecureDesktop;
        if (sessionFlagKnown && sessionLocked)
            return AgentDesktopState::Locked;
        return AgentDesktopState::SecureDesktop;
    }
};

struct AgentScreenCaptureResult {
    AgentScreenCaptureStatus status = AgentScreenCaptureStatus::CaptureFailed;
    AgentScreenCaptureCapability capability = AgentScreenCaptureCapability::CompatibilityCapture;
    QImage image;
    QString error;
    AgentDesktopState desktopState = AgentDesktopState::Unknown;
    // True means the platform backend reused a prior image after positively
    // determining that desktop pixels did not change.  Callers may skip
    // encoding and transport while retaining image compatibility.
    bool unchanged = false;

    [[nodiscard]] bool succeeded() const noexcept {
        return status == AgentScreenCaptureStatus::Success && !image.isNull();
    }
};

// The source deliberately only owns the GUI-facing part of capture. A future
// portal or platform implementation can replace it without touching callers
// or the media encoder.
class AgentScreenCaptureSource {
  public:
    virtual ~AgentScreenCaptureSource() = default;

    [[nodiscard]] virtual bool hasGuiApplication() const = 0;
    [[nodiscard]] virtual bool isGuiThread() const = 0;
    [[nodiscard]] virtual QString platformName() const = 0;
    [[nodiscard]] virtual int screenCount() const = 0;
    [[nodiscard]] virtual QScreen *screenAt(int screenIndex) const = 0;
    [[nodiscard]] virtual QPixmap grabDesktop(QScreen *screen) const = 0;
    // Native capture backends that already produce CPU images can bypass the
    // QImage -> QPixmap -> QImage round trip. Returning true means `image` is
    // authoritative, including a null image that represents a failed grab.
    [[nodiscard]] virtual bool grabDesktopImage(QScreen *, QImage *) const {
        return false;
    }
    [[nodiscard]] virtual AgentDesktopState desktopState() const {
        return AgentDesktopState::Interactive;
    }
    [[nodiscard]] virtual QImage secureDesktopImage() const {
        return {};
    }
    [[nodiscard]] virtual bool lastCaptureUnchanged() const {
        return false;
    }
    [[nodiscard]] virtual QImage desktopImage(const QPixmap &pixmap) const {
        return pixmap.toImage();
    }
};

class AgentScreenCapture final {
  public:
    struct Limits {
        int maximumDimension = 16 * 1024;
        qsizetype maximumPixels = 100'000'000;
    };

    explicit AgentScreenCapture(std::shared_ptr<const AgentScreenCaptureSource> source = {});
    AgentScreenCapture(std::shared_ptr<const AgentScreenCaptureSource> source, Limits limits);

    // Must be called from the QGuiApplication thread. The returned QImage has
    // devicePixelRatio 1 so its width and height are wire pixel dimensions.
    [[nodiscard]] AgentScreenCaptureResult capture(int screenIndex = 0) const;

  private:
    std::shared_ptr<const AgentScreenCaptureSource> m_source;
    Limits m_limits;
};

} // namespace remote::agent
