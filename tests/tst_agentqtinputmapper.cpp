#include "agent/AgentQtInputMapper.h"

#include <QtTest>

using namespace remote::agent;

class AgentQtInputMapperTest final : public QObject {
    Q_OBJECT
  private slots:
    void mapsWindowsShortcutAndModifiers();
    void mapsWaylandSuperKeys();
    void mapsEditingNavigationFunctionAndKeypadKeys();
    void rejectsUnknownAndLocalizedKeys();
    void mapsAspectFittedCoordinates();
    void mapsButtonsAndExplicitState();
    void mapsPhysicalAndTouchpadWheelInput();
    void boundsTextAndReleaseAll();
};

void AgentQtInputMapperTest::mapsWindowsShortcutAndModifiers() {
    const auto meta = AgentQtInputMapper::keyInput(Qt::Key_Meta, Qt::MetaModifier, 0x15b, true, false);
    QVERIFY(meta.has_value());
    QCOMPARE(meta->usage, 0xe3U);
    QCOMPARE(meta->modifiers, static_cast<std::uint16_t>(AgentModifierLeftGui));
    QCOMPARE(meta->action, AgentKeyAction::Press);
    const auto d = AgentQtInputMapper::keyInput(Qt::Key_D, Qt::MetaModifier, 0, true, false);
    QVERIFY(d.has_value());
    QCOMPARE(d->usage, 0x07U);
    QCOMPARE(d->modifiers, static_cast<std::uint16_t>(AgentModifierLeftGui));
    const auto release = AgentQtInputMapper::keyInput(Qt::Key_D, Qt::MetaModifier, 0, false, false);
    QVERIFY(release.has_value());
    QCOMPARE(release->action, AgentKeyAction::Release);
    const auto repeat = AgentQtInputMapper::keyInput(Qt::Key_D, Qt::MetaModifier, 0, true, true);
    QVERIFY(repeat.has_value());
    QCOMPARE(repeat->action, AgentKeyAction::Repeat);

    const auto del = AgentQtInputMapper::keyInput(Qt::Key_Delete,
                                                   Qt::ControlModifier | Qt::AltModifier, 0, true, false);
    QVERIFY(del.has_value());
    QCOMPARE(del->usage, 0x4cU);
    QCOMPARE(del->modifiers, static_cast<std::uint16_t>(AgentModifierLeftControl | AgentModifierLeftAlt));
}

void AgentQtInputMapperTest::mapsWaylandSuperKeys() {
    for (const int key : {int(Qt::Key_Super_L), int(Qt::Key_Super_R)}) {
        const auto usage = key == Qt::Key_Super_L ? 0xe3U : 0xe7U;
        const auto modifier = key == Qt::Key_Super_L ? AgentModifierLeftGui : AgentModifierRightGui;
        // Cover both ordinary item delivery and the native-capture path, which
        // forwards Qt key codes without native scan codes or modifier metadata.
        for (const auto modifiers : {Qt::KeyboardModifiers(Qt::NoModifier),
                                     Qt::KeyboardModifiers(Qt::MetaModifier)}) {
            for (const bool pressed : {true, false}) {
                const auto input = AgentQtInputMapper::keyInput(key, modifiers, 0, pressed, false);
                QVERIFY(input.has_value());
                QCOMPARE(input->usage, usage);
                QCOMPARE(input->modifiers, static_cast<std::uint16_t>(modifier));
                QCOMPARE(input->action, pressed ? AgentKeyAction::Press : AgentKeyAction::Release);
            }
        }
    }
}

void AgentQtInputMapperTest::mapsEditingNavigationFunctionAndKeypadKeys() {
    QCOMPARE(AgentQtInputMapper::usbHidUsage(Qt::Key_Left), std::optional<std::uint16_t>(0x50));
    QCOMPARE(AgentQtInputMapper::usbHidUsage(Qt::Key_F12), std::optional<std::uint16_t>(0x45));
    QCOMPARE(AgentQtInputMapper::usbHidUsage(Qt::Key_Insert), std::optional<std::uint16_t>(0x49));
    QCOMPARE(AgentQtInputMapper::usbHidUsage(Qt::Key_1, Qt::KeypadModifier),
             std::optional<std::uint16_t>(0x59));
    QCOMPARE(AgentQtInputMapper::usbHidUsage(Qt::Key_0, Qt::KeypadModifier),
             std::optional<std::uint16_t>(0x62));
    QCOMPARE(AgentQtInputMapper::usbHidUsage(Qt::Key_Enter, Qt::KeypadModifier),
             std::optional<std::uint16_t>(0x58));
    QCOMPARE(AgentQtInputMapper::usbHidUsage(Qt::Key_Control, Qt::NoModifier, 0x11d),
             std::optional<std::uint16_t>(0xe4));
}

void AgentQtInputMapperTest::rejectsUnknownAndLocalizedKeys() {
    QVERIFY(!AgentQtInputMapper::usbHidUsage(Qt::Key_unknown));
    QVERIFY(!AgentQtInputMapper::usbHidUsage(Qt::Key_Dead_Grave));
    QVERIFY(!AgentQtInputMapper::usbHidUsage(Qt::Key_ydiaeresis));
}

void AgentQtInputMapperTest::mapsAspectFittedCoordinates() {
    const QRectF content(10, 20, 100, 50);
    const auto topLeft = AgentQtInputMapper::normalizedPoint({10, 20}, content);
    QVERIFY(topLeft.has_value());
    QCOMPARE(topLeft->x, 0U);
    QCOMPARE(topLeft->y, 0U);
    const auto bottomRight = AgentQtInputMapper::normalizedPoint({110, 70}, content);
    QVERIFY(bottomRight.has_value());
    QCOMPARE(bottomRight->x, 65535U);
    QCOMPARE(bottomRight->y, 65535U);
    const auto center = AgentQtInputMapper::normalizedPoint({60, 45}, content);
    QVERIFY(center.has_value());
    QCOMPARE(center->x, 32768U);
    QCOMPARE(center->y, 32768U);
    QVERIFY(!AgentQtInputMapper::normalizedPoint({9.9, 45}, content));
    QVERIFY(!AgentQtInputMapper::normalizedPoint({60, 71}, content));
    QVERIFY(!AgentQtInputMapper::normalizedPoint({0, 0}, QRectF(0, 0, 0, 1)));
}

void AgentQtInputMapperTest::mapsButtonsAndExplicitState() {
    const auto press = AgentQtInputMapper::pointerButton(Qt::RightButton, Qt::LeftButton, true, 4, 5);
    QVERIFY(press.has_value());
    QCOMPARE(press->button, AgentPointerButton::Secondary);
    QCOMPARE(press->action, AgentButtonAction::Press);
    QCOMPARE(press->buttons, 0x05U);
    const auto release = AgentQtInputMapper::pointerButton(Qt::RightButton,
                                                            Qt::LeftButton | Qt::RightButton,
                                                            false, 4, 5);
    QVERIFY(release.has_value());
    QCOMPARE(release->buttons, 0x01U);
    QVERIFY(!AgentQtInputMapper::pointerButton(Qt::TaskButton, Qt::NoButton, true, 0, 0));
}

void AgentQtInputMapperTest::mapsPhysicalAndTouchpadWheelInput() {
    AgentQtWheelMapper mapper;
    const auto physical = mapper.consume({0, 120}, {}, 1, 2);
    QVERIFY(physical.has_value());
    QCOMPARE(physical->vertical, 1);
    QCOMPARE(physical->horizontal, 0);
    QVERIFY(!mapper.consume({0, 60}, {}, 1, 2));
    const auto accumulated = mapper.consume({0, 60}, {}, 1, 2);
    QVERIFY(accumulated.has_value());
    QCOMPARE(accumulated->vertical, 1);
    const auto horizontal = mapper.consume({-120, 0}, {}, 1, 2);
    QVERIFY(horizontal.has_value());
    QCOMPARE(horizontal->horizontal, -1);

    mapper.reset();
    QVERIFY(!mapper.consume({}, {0, 20}, 1, 2));
    const auto pixel = mapper.consume({}, {0, 20}, 1, 2);
    QVERIFY(pixel.has_value());
    QCOMPARE(pixel->vertical, 1);
    const auto capped = mapper.consume({0, 120 * 300}, {}, 1, 2);
    QVERIFY(capped.has_value());
    QCOMPARE(capped->vertical, AgentInputProtocol::MaximumWheelDetents);
    mapper.reset();
    QVERIFY(!mapper.consume({0, 60}, {}, 1, 2));
}

void AgentQtInputMapperTest::boundsTextAndReleaseAll() {
    const auto text = AgentQtInputMapper::committedText(QString::fromUtf8("\xE9\x87\x8D\xE8\xBF\x9E"));
    QVERIFY(text.has_value());
    QCOMPARE(text->utf8, QString::fromUtf8("\xE9\x87\x8D\xE8\xBF\x9E").toUtf8());
    QVERIFY(!AgentQtInputMapper::committedUtf8(QByteArray("\xc0\xaf", 2)));
    QVERIFY(!AgentQtInputMapper::committedText(QString(1025, QLatin1Char('a'))));
    QVERIFY(!AgentQtInputMapper::committedText(QStringLiteral("a\nb")));
    const auto release = AgentQtInputMapper::releaseAll(7);
    QCOMPARE(release.type, AgentInputType::ReleaseAll);
    QCOMPARE(release.sequence, 7ULL);
}

QTEST_MAIN(AgentQtInputMapperTest)
#include "tst_agentqtinputmapper.moc"
