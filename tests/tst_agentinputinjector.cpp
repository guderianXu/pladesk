#include "agent/AgentInputInjector.h"

#include <QtTest>

#include <vector>

using namespace remote::agent;

class FakeInjector final : public AgentInputInjector {
  public:
    explicit FakeInjector(const std::uint32_t capabilities = AgentInputCanPointerMove |
                                                             AgentInputCanPointerButtons |
                                                             AgentInputCanWheel |
                                                             AgentInputCanKeys | AgentInputCanText)
        : AgentInputInjector({AgentInputBackend::X11, capabilities, {}}) {}
    ~FakeInjector() override {
        static_cast<void>(releaseAll());
    }

    std::vector<AgentInputMessage> delivered;

  private:
    AgentInputInjectionResult injectNative(const AgentInputMessage &message) override {
        delivered.push_back(message);
        return result(true);
    }
};

class AgentInputInjectorTest final : public QObject {
    Q_OBJECT
  private slots:
    void tracksPressedStateAndReleasesIdempotently();
    void rejectsUnsupportedCapability();
    void reportsNativePlatformDecisionWithoutInjection();
    void keepsDefaultDesktopInputOutOfSecureBridge();
};

namespace {
AgentInputMessage key(const AgentKeyAction action) {
    AgentInputMessage message;
    message.type = AgentInputType::Key;
    message.key = {0x04, 0, action};
    return message;
}
AgentInputMessage button(const AgentButtonAction action) {
    AgentInputMessage message;
    message.type = AgentInputType::PointerButton;
    message.pointerButton = {AgentPointerButton::Primary, action,
                             static_cast<std::uint8_t>(action == AgentButtonAction::Press), 10, 20};
    return message;
}
} // namespace

void AgentInputInjectorTest::tracksPressedStateAndReleasesIdempotently() {
    FakeInjector injector;
    QVERIFY(injector.inject(key(AgentKeyAction::Press)).accepted);
    QVERIFY(injector.inject(button(AgentButtonAction::Press)).accepted);
    QVERIFY(injector.hasPressedInput());
    const auto released = injector.releaseAll();
    QVERIFY(released.accepted);
    QVERIFY(!injector.hasPressedInput());
    QCOMPARE(injector.delivered.size(), 4U);
    QCOMPARE(injector.delivered[2].key.action, AgentKeyAction::Release);
    QCOMPARE(injector.delivered[3].pointerButton.action, AgentButtonAction::Release);
    QCOMPARE(injector.delivered[3].pointerButton.x, 10U);
    QCOMPARE(injector.delivered[3].pointerButton.y, 20U);
    QVERIFY(injector.releaseAll().accepted);
    QCOMPARE(injector.delivered.size(), 4U);
}

void AgentInputInjectorTest::rejectsUnsupportedCapability() {
    FakeInjector injector(AgentInputCanPointerMove);
    const auto rejected = injector.inject(key(AgentKeyAction::Press));
    QVERIFY(!rejected.accepted);
    QCOMPARE(rejected.backend, AgentInputBackend::X11);
    QVERIFY(!rejected.error.isEmpty());
    QCOMPARE(injector.delivered.size(), 0U);
}

void AgentInputInjectorTest::reportsNativePlatformDecisionWithoutInjection() {
#if defined(Q_OS_LINUX)
    QCOMPARE(AgentInputInjector::nativePlatform(), AgentInputBackend::X11);
#elif defined(Q_OS_WIN)
    QCOMPARE(AgentInputInjector::nativePlatform(), AgentInputBackend::Windows);
#elif defined(Q_OS_ANDROID) || defined(Q_OS_MACOS)
    QCOMPARE(AgentInputInjector::nativePlatform(), AgentInputBackend::ControllerOnly);
#else
    QCOMPARE(AgentInputInjector::nativePlatform(), AgentInputBackend::Unsupported);
#endif
}

void AgentInputInjectorTest::keepsDefaultDesktopInputOutOfSecureBridge() {
    QVERIFY(!AgentWindowsInputRoutingPolicy::useSecureBridge(true, true, true));
    QVERIFY(AgentWindowsInputRoutingPolicy::useSecureBridge(true, true, false));
    QVERIFY(AgentWindowsInputRoutingPolicy::useSecureBridge(true, false, false));
    QVERIFY(!AgentWindowsInputRoutingPolicy::useSecureBridge(false, false, false));
}

QTEST_MAIN(AgentInputInjectorTest)
#include "tst_agentinputinjector.moc"
