#pragma once

#include "agent/AgentClipboardProtocol.h"
#include "agent/AgentTransport.h"

#include <QByteArray>
#include <QClipboard>
#include <QObject>
#include <QPointer>

#include <cstdint>
#include <functional>
#include <vector>

namespace remote::agent {

struct AgentClipboardChannelLink {
    std::function<AgentTransport::State()> state;
    std::function<bool(const std::vector<QByteArray> &)> sendBatch;
};

class AgentClipboardChannel final : public QObject {
    Q_OBJECT

  public:
    explicit AgentClipboardChannel(QClipboard *clipboard = nullptr, QObject *parent = nullptr);
    ~AgentClipboardChannel() override;

    void attachTransport(AgentTransport *transport);
    void attachLink(AgentClipboardChannelLink link);
    void detachTransport();

    [[nodiscard]] bool isAttached() const noexcept { return m_attached; }
    [[nodiscard]] bool publishLocalClipboard();
    void processClipboardMessage(const QByteArray &fragment);

  signals:
    void diagnostic(const QString &message);
    void remoteClipboardApplied();

  private:
    [[nodiscard]] bool connected() const;
    [[nodiscard]] static QByteArray fingerprint(const ClipboardPayload &payload);
    void clipboardChanged(QClipboard::Mode mode);
    void resetState();

    QPointer<QClipboard> m_clipboard;
    QPointer<AgentTransport> m_transport;
    AgentClipboardChannelLink m_link;
    QMetaObject::Connection m_messageConnection;
    QMetaObject::Connection m_stateConnection;
    QMetaObject::Connection m_destroyedConnection;
    QMetaObject::Connection m_clipboardConnection;
    AgentClipboardReceiver m_receiver;
    std::uint64_t m_nextTransferId = 1;
    QByteArray m_lastSentFingerprint;
    QByteArray m_suppressedFingerprint;
    bool m_attached = false;
    bool m_applyingRemote = false;
};

} // namespace remote::agent
