#include <QFile>
#include <QtTest>

class MobileUiContractTest final : public QObject {
    Q_OBJECT

private:
    static QByteArray read(const char *path) {
        QFile file(QString::fromUtf8(path));
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return file.readAll();
    }

private slots:
    void agentReturnPreservesConnection() {
        const QByteArray qml = read(REMOTE_ANDROID_QML_PATH);
        QVERIFY(!qml.isEmpty());
        const qsizetype marker = qml.indexOf("保持远程连接并返回设备列表");
        QVERIFY(marker >= 0);
        const QByteArray returnAction = qml.mid(marker, 320);
        QVERIFY(returnAction.contains("agentSessionDismissed = true"));
        QVERIFY(!returnAction.contains("deviceSessionController.disconnect()"));
    }

    void androidBackClosesTransientUiFirst() {
        const QByteArray qml = read(REMOTE_ANDROID_QML_PATH);
        QVERIFY(!qml.isEmpty());
        const qsizetype handler = qml.indexOf("onClosing: function(close)");
        const qsizetype rdpDisconnect = qml.indexOf("requestDisconnect(\"rdp\")", handler);
        const qsizetype agentReturn = qml.indexOf("agentSessionDismissed = true", handler);
        QVERIFY(handler >= 0);
        QVERIFY(qml.indexOf("sessionResolutionPopup.opened", handler) < rdpDisconnect);
        QVERIFY(qml.indexOf("fileTransferPanelVisible", handler) < rdpDisconnect);
        QVERIFY(agentReturn > rdpDisconnect);
    }

    void mobileSheetsAreHeightBoundAndScrollable() {
        const QByteArray display = read(REMOTE_MOBILE_DISPLAY_QML_PATH);
        const QByteArray transfer = read(REMOTE_FILE_TRANSFER_QML_PATH);
        QVERIFY(display.contains("viewportHeight - 24"));
        QVERIFY(display.contains("contentItem: Flickable"));
        QVERIFY(transfer.contains("parent.height - (mobile ? 24 : 48)"));
        QVERIFY(transfer.contains("contentItem: ScrollView"));
    }
};

QTEST_MAIN(MobileUiContractTest)
#include "tst_mobileuicontract.moc"
