#include "agent/AgentFileTransferController.h"
#include "agent/AgentTransport.h"

#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using remote::agent::AgentFileTransferController;
using remote::agent::AgentPeerRole;
using remote::agent::AgentTransport;

namespace {

void connectPeers(AgentTransport &controller, AgentTransport &controlled) {
    QObject::connect(&controller, &AgentTransport::localDescription, &controlled,
                     [&controlled](const QString &type, const QString &sdp) {
                         QVERIFY(controlled.setRemoteDescription(type, sdp));
                     });
    QObject::connect(&controlled, &AgentTransport::localDescription, &controller,
                     [&controller](const QString &type, const QString &sdp) {
                         QVERIFY(controller.setRemoteDescription(type, sdp));
                     });
    QObject::connect(&controller, &AgentTransport::localCandidate, &controlled,
                     [&controlled](const QString &candidate, const QString &mid) {
                         QVERIFY(controlled.addRemoteCandidate(candidate, mid));
                     });
    QObject::connect(&controlled, &AgentTransport::localCandidate, &controller,
                     [&controller](const QString &candidate, const QString &mid) {
                         QVERIFY(controller.addRemoteCandidate(candidate, mid));
                     });
}

QByteArray sourceBytes() {
    QByteArray bytes;
    bytes.reserve(300000);
    for (int index = 0; index < 300000; ++index)
        bytes.append(static_cast<char>((index * 31) & 0xff));
    return bytes;
}

} // namespace

class AgentFileTransferControllerTest final : public QObject {
    Q_OBJECT

  private slots:
    void streamsAndCommitsAfterHashVerification();
    void rejectionAndCancellationLeaveNoPartialFile();
};

void AgentFileTransferControllerTest::streamsAndCommitsAfterHashVerification() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString sourcePath = directory.filePath(QStringLiteral("发送.bin"));
    const QString destinationPath = directory.filePath(QStringLiteral("接收.bin"));
    QFile source(sourcePath);
    QVERIFY(source.open(QIODevice::WriteOnly));
    const QByteArray expected = sourceBytes();
    QCOMPARE(source.write(expected), expected.size());
    source.close();

    QByteArray key(32, '\x37');
    AgentTransport controllerTransport(AgentPeerRole::Controller);
    AgentTransport controlledTransport(AgentPeerRole::Controlled);
    QVERIFY(controllerTransport.setSessionKey(key));
    QVERIFY(controlledTransport.setSessionKey(key));
    connectPeers(controllerTransport, controlledTransport);
    QVERIFY(controlledTransport.start());
    QVERIFY(controllerTransport.start());
    QTRY_COMPARE_WITH_TIMEOUT(controllerTransport.state(), AgentTransport::State::Connected,
                              10'000);
    QTRY_COMPARE_WITH_TIMEOUT(controlledTransport.state(), AgentTransport::State::Connected,
                              10'000);

    AgentFileTransferController sender;
    AgentFileTransferController receiver;
    sender.attachTransport(&controllerTransport);
    receiver.attachTransport(&controlledTransport);
    QVERIFY(sender.sendFile(QUrl::fromLocalFile(sourcePath)));
    QTRY_COMPARE_WITH_TIMEOUT(receiver.state(), AgentFileTransferController::IncomingOffer, 5'000);
    QCOMPARE(receiver.fileName(), QStringLiteral("发送.bin"));
    QCOMPARE(receiver.totalBytes(), static_cast<quint64>(expected.size()));
    QVERIFY(receiver.acceptIncomingFile(QUrl::fromLocalFile(destinationPath)));
    QTRY_COMPARE_WITH_TIMEOUT(receiver.state(), AgentFileTransferController::Completed, 10'000);
    QTRY_COMPARE_WITH_TIMEOUT(sender.state(), AgentFileTransferController::Completed, 10'000);
    QCOMPARE(sender.progress(), 1.0);
    QCOMPARE(receiver.progress(), 1.0);

    QFile destination(destinationPath);
    QVERIFY(destination.open(QIODevice::ReadOnly));
    QCOMPARE(destination.readAll(), expected);
    controllerTransport.close();
    controlledTransport.close();
}

void AgentFileTransferControllerTest::rejectionAndCancellationLeaveNoPartialFile() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString sourcePath = directory.filePath(QStringLiteral("source.bin"));
    const QString destinationPath = directory.filePath(QStringLiteral("partial.bin"));
    QFile source(sourcePath);
    QVERIFY(source.open(QIODevice::WriteOnly));
    QCOMPARE(source.write(sourceBytes()), qsizetype{300000});
    source.close();

    QByteArray key(32, '\x44');
    AgentTransport a(AgentPeerRole::Controller);
    AgentTransport b(AgentPeerRole::Controlled);
    QVERIFY(a.setSessionKey(key));
    QVERIFY(b.setSessionKey(key));
    connectPeers(a, b);
    QVERIFY(b.start());
    QVERIFY(a.start());
    QTRY_COMPARE_WITH_TIMEOUT(a.state(), AgentTransport::State::Connected, 10'000);
    QTRY_COMPARE_WITH_TIMEOUT(b.state(), AgentTransport::State::Connected, 10'000);

    AgentFileTransferController sender;
    AgentFileTransferController receiver;
    sender.attachTransport(&a);
    receiver.attachTransport(&b);
    QVERIFY(sender.sendFile(QUrl::fromLocalFile(sourcePath)));
    QTRY_COMPARE_WITH_TIMEOUT(receiver.state(), AgentFileTransferController::IncomingOffer, 5'000);
    receiver.rejectIncoming();
    QTRY_COMPARE_WITH_TIMEOUT(sender.state(), AgentFileTransferController::Failed, 5'000);
    QVERIFY(!QFile::exists(destinationPath));

    QVERIFY(sender.sendFile(QUrl::fromLocalFile(sourcePath)));
    QTRY_COMPARE_WITH_TIMEOUT(receiver.state(), AgentFileTransferController::IncomingOffer, 5'000);
    QVERIFY(!receiver.acceptIncomingFile(QUrl{}));
    QTRY_COMPARE_WITH_TIMEOUT(sender.state(), AgentFileTransferController::Failed, 5'000);
    QVERIFY(!QFile::exists(destinationPath));

    QVERIFY(sender.sendFile(QUrl::fromLocalFile(sourcePath)));
    QTRY_COMPARE_WITH_TIMEOUT(receiver.state(), AgentFileTransferController::IncomingOffer, 5'000);
    QVERIFY(receiver.acceptIncomingFile(QUrl::fromLocalFile(destinationPath)));
    receiver.cancel();
    QTRY_VERIFY_WITH_TIMEOUT(sender.state() == AgentFileTransferController::Failed ||
                                 sender.state() == AgentFileTransferController::Completed,
                             5'000);
    QVERIFY(!QFile::exists(destinationPath));
    a.close();
    b.close();
}

QTEST_MAIN(AgentFileTransferControllerTest)
#include "tst_agentfiletransfercontroller.moc"
