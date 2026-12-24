#include "agent/AgentClipboardChannel.h"

#include "core/ClipboardMimeCodec.h"

#include <QCryptographicHash>
#include <QGuiApplication>
#include <QMimeData>
#include <QByteArrayView>

#include <limits>
#include <utility>

namespace remote::agent {

AgentClipboardChannel::AgentClipboardChannel(QClipboard *clipboard, QObject *parent)
    : QObject(parent),
      m_clipboard(clipboard ? clipboard
                            : (qobject_cast<QGuiApplication *>(QCoreApplication::instance())
                                   ? QGuiApplication::clipboard()
                                   : nullptr)) {}

AgentClipboardChannel::~AgentClipboardChannel() {
    detachTransport();
}

void AgentClipboardChannel::attachTransport(AgentTransport *transport) {
    detachTransport();
    if (!transport || !m_clipboard) {
        emit diagnostic(QStringLiteral("无法启用 Agent 剪贴板：当前会话没有系统剪贴板。"));
        return;
    }
    m_transport = transport;
    m_link.state = [transport] { return transport->state(); };
    m_link.sendBatch = [transport](const std::vector<QByteArray> &payloads) {
        return transport->sendClipboardBatch(payloads);
    };
    m_messageConnection =
        connect(transport, &AgentTransport::clipboardMessage, this,
                &AgentClipboardChannel::processClipboardMessage);
    m_stateConnection = connect(transport, &AgentTransport::stateChanged, this,
                                [this](const AgentTransport::State state) {
                                    if (state == AgentTransport::State::Disconnected ||
                                        state == AgentTransport::State::Failed ||
                                        state == AgentTransport::State::Closed)
                                        detachTransport();
                                });
    m_destroyedConnection = connect(transport, &QObject::destroyed, this, [this] {
        m_transport = nullptr;
        detachTransport();
    });
    attachLink(std::move(m_link));
    m_transport = transport;
}

void AgentClipboardChannel::attachLink(AgentClipboardChannelLink link) {
    // attachTransport installs its transport connections before reaching this
    // seam; do not disconnect them here. Tests use this method directly.
    if (m_attached)
        detachTransport();
    if (!m_clipboard || !link.state || !link.sendBatch) {
        emit diagnostic(QStringLiteral("无法启用 Agent 剪贴板：通道初始化不完整。"));
        return;
    }
    m_link = std::move(link);
    m_attached = true;
    m_clipboardConnection = connect(m_clipboard, &QClipboard::changed, this,
                                    &AgentClipboardChannel::clipboardChanged);
    if (connected())
        static_cast<void>(publishLocalClipboard());
}

void AgentClipboardChannel::detachTransport() {
    QObject::disconnect(m_messageConnection);
    QObject::disconnect(m_stateConnection);
    QObject::disconnect(m_destroyedConnection);
    QObject::disconnect(m_clipboardConnection);
    m_messageConnection = {};
    m_stateConnection = {};
    m_destroyedConnection = {};
    m_clipboardConnection = {};
    m_transport = nullptr;
    m_link = {};
    m_attached = false;
    resetState();
}

bool AgentClipboardChannel::connected() const {
    return m_attached && m_link.state && m_link.state() == AgentTransport::State::Connected;
}

QByteArray AgentClipboardChannel::fingerprint(const ClipboardPayload &payload) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto add = [&hash](const bool present, const QByteArray &bytes) {
        const char marker = present ? '\1' : '\0';
        hash.addData(QByteArrayView(&marker, 1));
        const quint64 size = static_cast<quint64>(bytes.size());
        char encodedSize[8]{};
        for (int index = 0; index < 8; ++index)
            encodedSize[index] = static_cast<char>(size >> (56 - index * 8));
        hash.addData(QByteArrayView(encodedSize, 8));
        if (present)
            hash.addData(bytes);
    };
    add(payload.hasText, payload.text.toUtf8());
    add(payload.hasHtml, payload.html.toUtf8());
    add(payload.hasImage, payload.png);
    return hash.result();
}

bool AgentClipboardChannel::publishLocalClipboard() {
    if (!connected() || !m_clipboard)
        return false;
    ClipboardPayload payload = ClipboardMimeCodec::fromMimeData(m_clipboard->mimeData());
    if (payload.isEmpty())
        return false;
    const QByteArray currentFingerprint = fingerprint(payload);
    if (currentFingerprint == m_suppressedFingerprint) {
        m_suppressedFingerprint.clear();
        payload.clear();
        return true;
    }
    if (currentFingerprint == m_lastSentFingerprint) {
        payload.clear();
        return true;
    }
    if (m_nextTransferId == 0)
        m_nextTransferId = 1;
    const auto fragments = AgentClipboardProtocol::encode(payload, m_nextTransferId);
    payload.clear();
    if (!fragments.has_value()) {
        emit diagnostic(QStringLiteral("剪贴板内容超过安全限制，未发送到远端。"));
        return false;
    }
    if (!m_link.sendBatch(*fragments)) {
        emit diagnostic(QStringLiteral("剪贴板通道繁忙，本次内容未发送。"));
        return false;
    }
    m_lastSentFingerprint = currentFingerprint;
    if (m_nextTransferId == std::numeric_limits<std::uint64_t>::max())
        m_nextTransferId = 1;
    else
        ++m_nextTransferId;
    return true;
}

void AgentClipboardChannel::processClipboardMessage(const QByteArray &fragment) {
    if (!m_attached || !m_clipboard)
        return;
    ClipboardPayload payload;
    const auto result = m_receiver.accept(fragment, &payload);
    if (result == AgentClipboardReceiveResult::Incomplete)
        return;
    if (result != AgentClipboardReceiveResult::Complete) {
        emit diagnostic(result == AgentClipboardReceiveResult::TooLarge
                            ? QStringLiteral("远端剪贴板内容超过安全限制，已拒绝。")
                            : QStringLiteral("远端剪贴板数据无效，已拒绝。"));
        return;
    }
    const QByteArray remoteFingerprint = fingerprint(payload);
    const ClipboardPayload local = ClipboardMimeCodec::fromMimeData(m_clipboard->mimeData());
    if (!local.isEmpty() && fingerprint(local) == remoteFingerprint) {
        payload.clear();
        return;
    }
    auto mimeData = ClipboardMimeCodec::toMimeData(payload);
    payload.clear();
    m_suppressedFingerprint = remoteFingerprint;
    m_applyingRemote = true;
    m_clipboard->setMimeData(mimeData.release(), QClipboard::Clipboard);
    m_applyingRemote = false;
    emit remoteClipboardApplied();
}

void AgentClipboardChannel::clipboardChanged(const QClipboard::Mode mode) {
    if (mode != QClipboard::Clipboard || m_applyingRemote)
        return;
    static_cast<void>(publishLocalClipboard());
}

void AgentClipboardChannel::resetState() {
    m_receiver.reset();
    m_nextTransferId = 1;
    m_lastSentFingerprint.clear();
    m_suppressedFingerprint.clear();
    m_applyingRemote = false;
}

} // namespace remote::agent
