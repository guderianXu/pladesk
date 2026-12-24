#include "agent/AgentDeviceModel.h"

#include <QtTest>

using remote::agent::AgentDeviceModel;

class AgentDeviceModelTest final : public QObject {
    Q_OBJECT
  private slots:
    void rejectsMalformedReplacementAtomically();
    void exposesTruthfulRoles();
};

static QJsonObject device(const QString &id, const QString &name, bool online = true,
                          bool busy = false) {
    return {{"id", id}, {"displayName", name}, {"platform", "linux"},
            {"protocolVersion", 1}, {"publicKey", QString::fromLatin1(QByteArray(32, 'x').toBase64())},
            {"capabilities", QJsonObject{{"screenCapture", true}}}, {"online", online},
            {"busy", busy}, {"lastSeenAt", QStringLiteral("2026-09-07T12:00:00.000Z")}};
}

void AgentDeviceModelTest::rejectsMalformedReplacementAtomically() {
    AgentDeviceModel model;
    const QString first(32, QLatin1Char('a'));
    QString error;
    QVERIFY(model.replaceFromServerJson({{"devices", QJsonArray{device(first, "Office")}}}, &error));
    QCOMPARE(model.count(), 1);
    QVERIFY(!model.replaceFromServerJson({{"devices", QJsonArray{device(QString(31, QLatin1Char('b')), "Bad")}}}, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.data(model.index(0, 0), AgentDeviceModel::IdRole).toString(), first);
}

void AgentDeviceModelTest::exposesTruthfulRoles() {
    AgentDeviceModel model;
    const QString local(32, QLatin1Char('a'));
    const QString remote(32, QLatin1Char('b'));
    model.setLocalDeviceId(local);
    QVERIFY(model.replaceFromServerJson({{"devices", QJsonArray{device(local, "Here"), device(remote, "There", true, true)}}}));
    QCOMPARE(model.data(model.index(0, 0), AgentDeviceModel::StatusRole).toInt(), int(AgentDeviceModel::ThisDevice));
    QVERIFY(!model.data(model.index(0, 0), AgentDeviceModel::CanConnectRole).toBool());
    QCOMPARE(model.remoteCount(), 1);
    QCOMPARE(model.data(model.index(0, 0), AgentDeviceModel::DiagnosticReasonRole).toString(),
             QStringLiteral("当前电脑已添加到账户"));
    QCOMPARE(model.data(model.index(1, 0), AgentDeviceModel::StatusLabelRole).toString(), QStringLiteral("使用中"));
    QVERIFY(!model.data(model.index(1, 0), AgentDeviceModel::CanConnectRole).toBool());
}

QTEST_MAIN(AgentDeviceModelTest)
#include "tst_agentdevicemodel.moc"
