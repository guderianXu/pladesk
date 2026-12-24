#include "agent/AgentWaylandTextInput.h"

#include <QtTest>

using namespace remote::agent;

class AgentWaylandTextInputTest final : public QObject {
    Q_OBJECT

  private slots:
    void mapsLatinAndUnicodeKeysyms();
    void rejectsInvalidOrControlText();
};

void AgentWaylandTextInputTest::mapsLatinAndUnicodeKeysyms() {
    const auto result = agentWaylandTextKeysyms(QString::fromUtf8("Aé中😀").toUtf8());
    QVERIFY(result.has_value());
    QCOMPARE(*result, QList<uint>({0x41U, 0xe9U, 0x01004e2dU, 0x0101f600U}));
}

void AgentWaylandTextInputTest::rejectsInvalidOrControlText() {
    QVERIFY(!agentWaylandTextKeysyms({}).has_value());
    QVERIFY(!agentWaylandTextKeysyms(QByteArray("a\0b", 3)).has_value());
    QVERIFY(!agentWaylandTextKeysyms(QByteArray("\xc0\xaf", 2)).has_value());
    QVERIFY(!agentWaylandTextKeysyms(QByteArray("line\n", 5)).has_value());
    QVERIFY(!agentWaylandTextKeysyms(QByteArray(1025, 'a')).has_value());
}

QTEST_APPLESS_MAIN(AgentWaylandTextInputTest)

#include "tst_agentwaylandtextinput.moc"
