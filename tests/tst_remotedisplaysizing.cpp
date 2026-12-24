#include "core/RemoteDisplaySizing.h"

#include <QTest>

namespace remote {

class RemoteDisplaySizingTest final : public QObject {
    Q_OBJECT

  private slots:
    void compatibilityScalingChangesTheRemoteWorkspace();
    void compatibilityScalingKeepsSmallPresetsValid();
    void serverDpiModePreservesTheFramebuffer();
    void normalizesProtocolBounds();
};

void RemoteDisplaySizingTest::compatibilityScalingChangesTheRemoteWorkspace() {
    const auto twoHundred = remoteDisplayLayout(3840, 2160, 200, RemoteScalingMode::Compatibility);
    QCOMPARE(twoHundred.width, std::uint32_t{1920});
    QCOMPARE(twoHundred.height, std::uint32_t{1080});
    QCOMPARE(twoHundred.contentScaleFactor, std::uint32_t{200});
    QCOMPARE(twoHundred.protocolDesktopScaleFactor, std::uint32_t{100});

    const auto threeHundred =
        remoteDisplayLayout(3840, 2160, 300, RemoteScalingMode::Compatibility);
    QCOMPARE(threeHundred.width, std::uint32_t{1280});
    QCOMPARE(threeHundred.height, std::uint32_t{720});
}

void RemoteDisplaySizingTest::compatibilityScalingKeepsSmallPresetsValid() {
    const auto layout = remoteDisplayLayout(1280, 720, 300, RemoteScalingMode::Compatibility);
    QCOMPARE(layout.width, std::uint32_t{426});
    QCOMPARE(layout.height, std::uint32_t{240});
    QVERIFY((layout.width % 2) == 0);
}

void RemoteDisplaySizingTest::serverDpiModePreservesTheFramebuffer() {
    const auto layout = remoteDisplayLayout(3840, 2160, 200, RemoteScalingMode::ServerDpi);
    QCOMPARE(layout.width, std::uint32_t{3840});
    QCOMPARE(layout.height, std::uint32_t{2160});
    QCOMPARE(layout.contentScaleFactor, std::uint32_t{200});
    QCOMPARE(layout.protocolDesktopScaleFactor, std::uint32_t{200});
}

void RemoteDisplaySizingTest::normalizesProtocolBounds() {
    const auto layout = remoteDisplayLayout(91, 99, 999, RemoteScalingMode::Compatibility);
    QCOMPARE(layout.width, kMinimumRemoteFramebufferWidth);
    QCOMPARE(layout.height, kMinimumRemoteFramebufferHeight);
    QCOMPARE(layout.contentScaleFactor, std::uint32_t{500});
    QCOMPARE(layout.protocolDesktopScaleFactor, std::uint32_t{100});
}

} // namespace remote

QTEST_GUILESS_MAIN(remote::RemoteDisplaySizingTest)

#include "tst_remotedisplaysizing.moc"
