#include "agent/AgentClipboardChannel.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QSignalSpy>
#include <QtTest>

using remote::ClipboardPayload;
using remote::agent::AgentClipboardChannel;
using remote::agent::AgentClipboardChannelLink;
using remote::agent::AgentClipboardProtocol;
using remote::agent::AgentTransport;

class AgentClipboardChannelTest final : public QObject {
    Q_OBJECT

  private slots:
    void synchronizesBothDirectionsWithoutEcho();
};

void AgentClipboardChannelTest::synchronizesBothDirectionsWithoutEcho() {
    QClipboard *clipboard = QGuiApplication::clipboard();
    QVERIFY(clipboard);
    clipboard->setText(QStringLiteral("本地初始内容"));

    std::vector<std::vector<QByteArray>> sent;
    AgentClipboardChannel channel(clipboard);
    QSignalSpy applied(&channel, &AgentClipboardChannel::remoteClipboardApplied);
    channel.attachLink({[] { return AgentTransport::State::Connected; },
                        [&sent](const std::vector<QByteArray> &batch) {
                            sent.push_back(batch);
                            return true;
                        }});
    QCOMPARE(sent.size(), std::size_t(1));

    ClipboardPayload remote;
    remote.hasText = true;
    remote.text = QStringLiteral("远端内容");
    const auto fragments = AgentClipboardProtocol::encode(remote, 88);
    QVERIFY(fragments.has_value());
    for (const QByteArray &fragment : *fragments)
        channel.processClipboardMessage(fragment);
    QCOMPARE(applied.size(), 1);
    QCOMPARE(clipboard->text(), remote.text);
    // QClipboard::changed may be synchronous or queued depending on the QPA
    // backend. In either case the remote content must never be reflected.
    QCoreApplication::processEvents();
    QCOMPARE(sent.size(), std::size_t(1));

    clipboard->setText(QStringLiteral("新的本地内容"));
    QTRY_COMPARE(sent.size(), std::size_t(2));
    channel.detachTransport();
}

QTEST_MAIN(AgentClipboardChannelTest)
#include "tst_agentclipboardchannel.moc"
