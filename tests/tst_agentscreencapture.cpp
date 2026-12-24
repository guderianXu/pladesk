#include "agent/AgentScreenCapture.h"

#include <QtTest>

#include <memory>

using remote::agent::AgentDesktopState;
using remote::agent::agentDesktopStateToken;
using remote::agent::AgentScreenCapture;
using remote::agent::AgentScreenCaptureCapability;
using remote::agent::AgentScreenCaptureDxgiPolicy;
using remote::agent::AgentScreenCapturePixelPolicy;
using remote::agent::AgentScreenCaptureResult;
using remote::agent::AgentScreenCaptureSource;
using remote::agent::AgentScreenCaptureStatus;
using remote::agent::AgentWindowsDesktopStatePolicy;

class FakeScreenCaptureSource final : public AgentScreenCaptureSource {
  public:
    bool guiApplication = true;
    bool guiThread = true;
    QString platform = QStringLiteral("xcb");
    int availableScreens = 1;
    QScreen *selectedScreen = reinterpret_cast<QScreen *>(static_cast<quintptr>(1));
    QPixmap pixmap;
    bool directImageCapture = false;
    QImage directImage;
    bool overrideDesktopImage = false;
    QImage desktopImageOverride;
    QImage secureDesktopImageOverride;
    bool captureUnchanged = false;
    AgentDesktopState reportedDesktopState = AgentDesktopState::Interactive;
    mutable int selectedIndex = -1;
    mutable QScreen *grabbedScreen = nullptr;

    [[nodiscard]] bool hasGuiApplication() const override {
        return guiApplication;
    }
    [[nodiscard]] bool isGuiThread() const override {
        return guiThread;
    }
    [[nodiscard]] QString platformName() const override {
        return platform;
    }
    [[nodiscard]] int screenCount() const override {
        return availableScreens;
    }
    [[nodiscard]] QScreen *screenAt(int screenIndex) const override {
        selectedIndex = screenIndex;
        return screenIndex == 0 ? selectedScreen : nullptr;
    }
    [[nodiscard]] QPixmap grabDesktop(QScreen *screen) const override {
        grabbedScreen = screen;
        return pixmap;
    }
    [[nodiscard]] bool grabDesktopImage(QScreen *screen, QImage *image) const override {
        if (!directImageCapture)
            return false;
        grabbedScreen = screen;
        *image = directImage;
        return true;
    }
    [[nodiscard]] QImage desktopImage(const QPixmap &capturedPixmap) const override {
        return overrideDesktopImage ? desktopImageOverride
                                    : AgentScreenCaptureSource::desktopImage(capturedPixmap);
    }
    [[nodiscard]] bool lastCaptureUnchanged() const override {
        return captureUnchanged;
    }
    [[nodiscard]] AgentDesktopState desktopState() const override {
        return reportedDesktopState;
    }
    [[nodiscard]] QImage secureDesktopImage() const override {
        return secureDesktopImageOverride;
    }
};

class AgentScreenCaptureTest : public QObject {
    Q_OBJECT

  private slots:
    void normalizesDprAndFormat();
    void selectsRequestedScreen();
    void reportsNoScreen();
    void reportsNullCapture();
    void propagatesUnchangedCaptureMetadata();
    void bypassesPixmapRoundTripForNativeImages();
    void preservesDirectlyEncodableNativePixelLayout();
    void dxgiCapturePolicyIsNonBlockingAndBoundsFallback();
    void windowsInputDesktopOverridesStaleWtsLockState();
    void rejectsInvalidAndOversizedImages();
    void reportsStablePrerequisiteAndWaylandStatuses();
    void usesSecureBridgeForLockedDesktopCapture();
};

void AgentScreenCaptureTest::normalizesDprAndFormat() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    QImage image(40, 20, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::red);
    image.setDevicePixelRatio(2.0);
    source->pixmap = QPixmap::fromImage(image);
    AgentScreenCapture capture(source);

    const AgentScreenCaptureResult result = capture.capture();
    QCOMPARE(result.status, AgentScreenCaptureStatus::Success);
    QCOMPARE(result.capability, AgentScreenCaptureCapability::CompatibilityCapture);
    QVERIFY(result.succeeded());
    QVERIFY(!result.unchanged);
    QCOMPARE(result.image.size(), QSize(40, 20));
    QCOMPARE(result.image.devicePixelRatio(), 1.0);
    QCOMPARE(result.image.format(), QImage::Format_RGBA8888);
    QVERIFY(result.error.isEmpty());
}

void AgentScreenCaptureTest::selectsRequestedScreen() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    source->availableScreens = 2;
    source->pixmap = QPixmap::fromImage(QImage(2, 2, QImage::Format_RGB32));
    AgentScreenCapture capture(source);

    const AgentScreenCaptureResult result = capture.capture(0);
    QCOMPARE(result.status, AgentScreenCaptureStatus::Success);
    QCOMPARE(source->selectedIndex, 0);
    QCOMPARE(source->grabbedScreen, source->selectedScreen);
    QCOMPARE(capture.capture(1).status, AgentScreenCaptureStatus::NoScreen);
}

void AgentScreenCaptureTest::reportsNoScreen() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    source->availableScreens = 0;
    AgentScreenCapture capture(source);

    const AgentScreenCaptureResult result = capture.capture();
    QCOMPARE(result.status, AgentScreenCaptureStatus::NoScreen);
    QCOMPARE(result.error, QStringLiteral("请求的桌面屏幕不可用。"));
    QVERIFY(!result.succeeded());
}

void AgentScreenCaptureTest::reportsNullCapture() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    AgentScreenCapture capture(source);

    const AgentScreenCaptureResult result = capture.capture();
    QCOMPARE(result.status, AgentScreenCaptureStatus::CaptureFailed);
    QCOMPARE(result.error, QStringLiteral("Qt 兼容采集未返回画面。"));
    QVERIFY(result.image.isNull());
}

void AgentScreenCaptureTest::propagatesUnchangedCaptureMetadata() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    source->pixmap = QPixmap::fromImage(QImage(2, 2, QImage::Format_RGB32));
    source->captureUnchanged = true;
    AgentScreenCapture capture(source);

    const AgentScreenCaptureResult result = capture.capture();
    QVERIFY(result.succeeded());
    QVERIFY(result.unchanged);
    QVERIFY(!result.image.isNull());
}

void AgentScreenCaptureTest::bypassesPixmapRoundTripForNativeImages() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    source->directImageCapture = true;
    source->directImage = QImage(32, 18, QImage::Format_RGBA8888);
    source->directImage.fill(Qt::green);
    AgentScreenCapture capture(source);

    const AgentScreenCaptureResult result = capture.capture();
    QVERIFY(result.succeeded());
    QCOMPARE(result.image.size(), QSize(32, 18));
    QVERIFY(source->pixmap.isNull());
    QCOMPARE(source->grabbedScreen, source->selectedScreen);
}

void AgentScreenCaptureTest::preservesDirectlyEncodableNativePixelLayout() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    source->directImageCapture = true;
    source->directImage = QImage(32, 18, QImage::Format_ARGB32);
    source->directImage.fill(Qt::green);
    AgentScreenCapture capture(source);

    const AgentScreenCaptureResult result = capture.capture();
    QVERIFY(result.succeeded());
    QCOMPARE(result.image.format(), QImage::Format_ARGB32);
    QVERIFY(AgentScreenCapturePixelPolicy::canEncodeWithoutNormalization(result.image.format()));
    QVERIFY(!AgentScreenCapturePixelPolicy::canEncodeWithoutNormalization(
        QImage::Format_ARGB32_Premultiplied));
}

void AgentScreenCaptureTest::dxgiCapturePolicyIsNonBlockingAndBoundsFallback() {
    constexpr unsigned int oneFrameAt60FpsMs = 1000U / 60U;
    QCOMPARE(AgentScreenCaptureDxgiPolicy::steadyStateAcquireTimeoutMs, 0U);
    QVERIFY(AgentScreenCaptureDxgiPolicy::steadyStateAcquireTimeoutMs < oneFrameAt60FpsMs);
    QVERIFY(AgentScreenCaptureDxgiPolicy::shouldUseCompatibilityFallback(false, 0));
    QVERIFY(!AgentScreenCaptureDxgiPolicy::shouldUseCompatibilityFallback(false, 1));
    QVERIFY(!AgentScreenCaptureDxgiPolicy::shouldUseCompatibilityFallback(true, 0));
}

void AgentScreenCaptureTest::windowsInputDesktopOverridesStaleWtsLockState() {
    QCOMPARE(AgentWindowsDesktopStatePolicy::resolve(true, true, true, true, true),
             AgentDesktopState::Interactive);
    QCOMPARE(AgentWindowsDesktopStatePolicy::resolve(true, true, false, true, false),
             AgentDesktopState::SecureDesktop);
    QCOMPARE(AgentWindowsDesktopStatePolicy::resolve(true, false, false, true, true),
             AgentDesktopState::Locked);
    QCOMPARE(AgentWindowsDesktopStatePolicy::resolve(false, true, true, false, false),
             AgentDesktopState::Disconnected);
}

void AgentScreenCaptureTest::rejectsInvalidAndOversizedImages() {
    auto invalidSource = std::make_shared<FakeScreenCaptureSource>();
    invalidSource->pixmap = QPixmap::fromImage(QImage(1, 1, QImage::Format_RGB32));
    invalidSource->overrideDesktopImage = true;
    AgentScreenCapture invalidCapture(invalidSource);
    QCOMPARE(invalidCapture.capture().status, AgentScreenCaptureStatus::InvalidImage);

    auto oversizedSource = std::make_shared<FakeScreenCaptureSource>();
    oversizedSource->pixmap = QPixmap::fromImage(QImage(10, 2, QImage::Format_RGB32));
    AgentScreenCapture::Limits limits;
    limits.maximumDimension = 8;
    limits.maximumPixels = 16;
    AgentScreenCapture oversizedCapture(oversizedSource, limits);
    const AgentScreenCaptureResult result = oversizedCapture.capture();
    QCOMPARE(result.status, AgentScreenCaptureStatus::ImageTooLarge);
    QCOMPARE(result.error, QStringLiteral("桌面画面超过安全编码尺寸限制。"));
}

void AgentScreenCaptureTest::reportsStablePrerequisiteAndWaylandStatuses() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    source->guiApplication = false;
    AgentScreenCapture capture(source);
    QCOMPARE(capture.capture().status, AgentScreenCaptureStatus::NoGuiApplication);
    QCOMPARE(capture.capture().error, QStringLiteral("桌面采集需要图形应用环境。"));

    source->guiApplication = true;
    source->guiThread = false;
    QCOMPARE(capture.capture().status, AgentScreenCaptureStatus::NotGuiThread);

    source->guiThread = true;
    source->platform = QStringLiteral("wayland");
    const AgentScreenCaptureResult wayland = capture.capture();
    QCOMPARE(wayland.status, AgentScreenCaptureStatus::PortalBackendRequired);
    QCOMPARE(wayland.capability, AgentScreenCaptureCapability::PortalBackendRequired);
    QCOMPARE(wayland.error, QStringLiteral("Wayland 桌面采集需要系统门户授权。"));
}

void AgentScreenCaptureTest::usesSecureBridgeForLockedDesktopCapture() {
    auto source = std::make_shared<FakeScreenCaptureSource>();
    source->pixmap = QPixmap::fromImage(QImage(2, 2, QImage::Format_RGB32));
    AgentScreenCapture capture(source);

    source->reportedDesktopState = AgentDesktopState::Locked;
    AgentScreenCaptureResult result = capture.capture();
    QCOMPARE(result.status, AgentScreenCaptureStatus::DesktopUnavailable);
    QCOMPARE(result.desktopState, AgentDesktopState::Locked);
    QCOMPARE(agentDesktopStateToken(result.desktopState), QStringLiteral("locked"));
    QVERIFY(source->grabbedScreen == nullptr);

    source->secureDesktopImageOverride = QImage(4, 3, QImage::Format_ARGB32);
    source->secureDesktopImageOverride.fill(Qt::blue);
    result = capture.capture();
    QCOMPARE(result.status, AgentScreenCaptureStatus::Success);
    QCOMPARE(result.desktopState, AgentDesktopState::Locked);
    QCOMPARE(result.image.size(), QSize(4, 3));
    QCOMPARE(result.image.format(), QImage::Format_ARGB32);
    QVERIFY(AgentScreenCapturePixelPolicy::canEncodeWithoutNormalization(result.image.format()));

    source->secureDesktopImageOverride = {};
    source->reportedDesktopState = AgentDesktopState::SecureDesktop;
    result = capture.capture();
    QCOMPARE(result.status, AgentScreenCaptureStatus::DesktopUnavailable);
    QCOMPARE(agentDesktopStateToken(result.desktopState), QStringLiteral("secure-desktop"));
    QVERIFY(source->grabbedScreen == nullptr);
}

QTEST_MAIN(AgentScreenCaptureTest)
#include "tst_agentscreencapture.moc"
