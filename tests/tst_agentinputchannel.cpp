#include "agent/AgentInputChannel.h"
#include "agent/AgentSessionProtocol.h"

#include <QtTest>

#include <memory>
#include <vector>

using namespace remote::agent;

class FakeInjector final : public AgentInputInjector {
  public:
    FakeInjector()
        : AgentInputInjector({AgentInputBackend::X11,
                              AgentInputCanPointerMove | AgentInputCanPointerButtons |
                                  AgentInputCanWheel | AgentInputCanKeys | AgentInputCanText,
                              {}}) {}

    std::vector<AgentInputMessage> delivered;

  private:
    AgentInputInjectionResult injectNative(const AgentInputMessage &message) override {
        delivered.push_back(message);
        return result(true);
    }
};

class AgentInputChannelTest final : public QObject {
    Q_OBJECT
  private slots:
    void controllerValidatesSendsAndResetsSequence();
    void controlledDispatchesOnlyAcceptedMessages();
    void sendFailureIsVisible();
    void reconnectGenerationIgnoresOldQueuedIngress();
    void closeAndDestroyReleasePressedInputOnce();
    void validSessionEnvelopeYieldsSilently();
    void pointerMotionUsesReplaceableControlPath();
};

namespace {
QByteArray wire(const AgentInputMessage &message) {
    const auto encoded = AgentInputProtocol::encode(message);
    Q_ASSERT(encoded.has_value());
    return *encoded;
}

AgentInputMessage key(const std::uint64_t sequence, const AgentKeyAction action) {
    AgentInputMessage message;
    message.type = AgentInputType::Key;
    message.sequence = sequence;
    message.key = {0x04, 0, action};
    return message;
}

AgentInputChannelLink connectedLink(std::vector<QByteArray> *sent, bool *sendResult = nullptr) {
    const auto sender = [sent, sendResult](QByteArray payload) {
        if (sent)
            sent->push_back(std::move(payload));
        return !sendResult || *sendResult;
    };
    return {
        [] { return AgentTransport::State::Connected; },
        sender,
        sender,
    };
}

std::size_t releases(const std::vector<AgentInputMessage> &messages) {
    std::size_t count = 0;
    for (const auto &message : messages) {
        if (message.type == AgentInputType::Key && message.key.action == AgentKeyAction::Release)
            ++count;
    }
    return count;
}
} // namespace

void AgentInputChannelTest::pointerMotionUsesReplaceableControlPath() {
    AgentInputChannel channel(AgentInputChannelRole::Controller);
    int regular = 0;
    int replaceable = 0;
    channel.attachLink({
        [] { return AgentTransport::State::Connected; },
        [&regular](QByteArray) {
            ++regular;
            return true;
        },
        [&replaceable](QByteArray) {
            ++replaceable;
            return true;
        },
    });
    QVERIFY(channel.sendPointerMove(10, 20));
    QVERIFY(channel.sendKey(0x04, 0, AgentKeyAction::Press));
    QCOMPARE(replaceable, 1);
    QCOMPARE(regular, 1);
    channel.detachTransport();
}

void AgentInputChannelTest::controllerValidatesSendsAndResetsSequence() {
    AgentInputChannel channel(AgentInputChannelRole::Controller);
    std::vector<QByteArray> firstSession;
    channel.attachLink(connectedLink(&firstSession));
    QVERIFY(channel.sendPointerMove(0, 65535));
    QVERIFY(!channel.sendWheel(121, 0, 0, 0));
    QVERIFY(channel.sendKey(0x04, AgentModifierLeftShift, AgentKeyAction::Press));
    QCOMPARE(firstSession.size(), 2U);
    const auto first = AgentInputProtocol::decode(firstSession[0]);
    const auto second = AgentInputProtocol::decode(firstSession[1]);
    QVERIFY(first.has_value());
    QVERIFY(second.has_value());
    QCOMPARE(first->sequence, 1ULL);
    QCOMPARE(second->sequence, 2ULL);

    channel.detachTransport(); // Deliberate detach sends ReleaseAll while connected.
    QVERIFY(firstSession.size() == 3U);
    std::vector<QByteArray> secondSession;
    channel.attachLink(connectedLink(&secondSession));
    QVERIFY(channel.sendText(QByteArrayLiteral("safe text")));
    const auto reconnected = AgentInputProtocol::decode(secondSession[0]);
    QVERIFY(reconnected.has_value());
    QCOMPARE(reconnected->sequence, 1ULL);
    channel.detachTransport();
}

void AgentInputChannelTest::controlledDispatchesOnlyAcceptedMessages() {
    auto fake = std::make_unique<FakeInjector>();
    auto *injector = fake.get();
    AgentInputChannel channel(AgentInputChannelRole::Controlled, std::move(fake));
    std::vector<QByteArray> unused;
    channel.attachLink(connectedLink(&unused));
    QSignalSpy rejected(&channel, &AgentInputChannel::messageRejected);

    channel.processControlMessage(wire(key(2, AgentKeyAction::Press)));
    channel.processControlMessage(wire(key(2, AgentKeyAction::Press))); // duplicate
    channel.processControlMessage(wire(key(1, AgentKeyAction::Press))); // stale
    QCOMPARE(injector->delivered.size(), 1U);
    QCOMPARE(rejected.count(), 2);

    for (std::uint64_t sequence = 3; sequence < 3 + AgentInputProtocol::MaximumWheelEventsPerSecond;
         ++sequence) {
        AgentInputMessage wheel;
        wheel.type = AgentInputType::Wheel;
        wheel.sequence = sequence;
        wheel.wheel = {0, 1, 0, 0};
        channel.processControlMessage(wire(wheel));
    }
    AgentInputMessage flooded;
    flooded.type = AgentInputType::Wheel;
    flooded.sequence = 3 + AgentInputProtocol::MaximumWheelEventsPerSecond;
    flooded.wheel = {0, 1, 0, 0};
    channel.processControlMessage(wire(flooded));
    QCOMPARE(injector->delivered.size(), 1U + AgentInputProtocol::MaximumWheelEventsPerSecond);
    QCOMPARE(rejected.count(), 3);
}

void AgentInputChannelTest::sendFailureIsVisible() {
    AgentInputChannel channel(AgentInputChannelRole::Controller);
    std::vector<QByteArray> sent;
    bool sendResult = false;
    channel.attachLink(connectedLink(&sent, &sendResult));
    QSignalSpy diagnostics(&channel, &AgentInputChannel::diagnostic);
    QVERIFY(!channel.sendReleaseAll());
    QCOMPARE(sent.size(), 1U);
    QCOMPARE(diagnostics.count(), 1);
    QVERIFY(!diagnostics.at(0).at(0).toString().contains(QStringLiteral("AIP1")));
    channel.detachTransport();
}

void AgentInputChannelTest::reconnectGenerationIgnoresOldQueuedIngress() {
    auto fake = std::make_unique<FakeInjector>();
    auto *injector = fake.get();
    AgentInputChannel channel(AgentInputChannelRole::Controlled, std::move(fake));
    AgentTransport oldTransport(AgentPeerRole::Controlled);
    AgentTransport newTransport(AgentPeerRole::Controlled);
    channel.attachTransport(&oldTransport);
    const auto oldWire = wire(key(1, AgentKeyAction::Press));
    QVERIFY(QMetaObject::invokeMethod(&oldTransport, "controlMessage", Qt::QueuedConnection,
                                      Q_ARG(QByteArray, oldWire)));
    channel.attachTransport(&newTransport);
    QCoreApplication::processEvents();
    QCOMPARE(injector->delivered.size(), 0U);
    channel.processControlMessage(wire(key(1, AgentKeyAction::Press)));
    QCOMPARE(injector->delivered.size(), 1U);
    channel.detachTransport();
}

void AgentInputChannelTest::closeAndDestroyReleasePressedInputOnce() {
    auto fake = std::make_unique<FakeInjector>();
    auto *injector = fake.get();
    AgentInputChannel closedChannel(AgentInputChannelRole::Controlled, std::move(fake));
    AgentTransport transport(AgentPeerRole::Controlled);
    closedChannel.attachTransport(&transport);
    closedChannel.processControlMessage(wire(key(1, AgentKeyAction::Press)));
    transport.close();
    QVERIFY(!closedChannel.isAttached());
    QCOMPARE(releases(injector->delivered), 1U);
    transport.close();
    QCOMPARE(releases(injector->delivered), 1U);

    auto secondFake = std::make_unique<FakeInjector>();
    auto *secondInjector = secondFake.get();
    AgentInputChannel destroyedChannel(AgentInputChannelRole::Controlled, std::move(secondFake));
    auto dyingTransport = std::make_unique<AgentTransport>(AgentPeerRole::Controlled);
    destroyedChannel.attachTransport(dyingTransport.get());
    destroyedChannel.processControlMessage(wire(key(1, AgentKeyAction::Press)));
    dyingTransport.reset();
    QVERIFY(!destroyedChannel.isAttached());
    QCOMPARE(releases(secondInjector->delivered), 1U);
}

void AgentInputChannelTest::validSessionEnvelopeYieldsSilently() {
    auto fake = std::make_unique<FakeInjector>();
    auto *injector = fake.get();
    AgentInputChannel channel(AgentInputChannelRole::Controlled, std::move(fake));
    std::vector<QByteArray> unused;
    channel.attachLink(connectedLink(&unused));
    QSignalSpy rejected(&channel, &AgentInputChannel::messageRejected);

    AgentSessionState state;
    state.requestedMode = AgentSessionMode::VirtualDisplay;
    state.status = QStringLiteral("rejected");
    state.errorCode = QStringLiteral("virtual-display-unavailable");
    state.desktopState = QStringLiteral("unknown");
    state.actualDisplayMode = AgentSessionMode::PhysicalMirror;
    state.actualDpiScale = 100;
    state.activeCodec = QStringLiteral("jpeg");
    state.captureBackend = QStringLiteral("qt-desktop-capture");
    const auto envelope = AgentSessionProtocol::encode(state);
    QVERIFY(envelope.has_value());
    channel.processControlMessage(*envelope);
    QCOMPARE(injector->delivered.size(), 0U);
    QCOMPARE(rejected.count(), 0);

    // An invalid/unknown-version envelope is not considered verified and
    // therefore retains the existing malformed-control rejection behavior.
    QByteArray unknownVersion = *envelope;
    unknownVersion.replace("\"version\":1", "\"version\":2");
    channel.processControlMessage(unknownVersion);
    QCOMPARE(rejected.count(), 1);
}

QTEST_MAIN(AgentInputChannelTest)
#include "tst_agentinputchannel.moc"
