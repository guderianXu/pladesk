#include "agent/AgentFileTransferController.h"

#include "agent/AgentSessionController.h"
#include "agent/AgentTransport.h"

#include <QFileInfo>
#include <QDir>
#include <QRandomGenerator>
#include <QStandardPaths>

#include <algorithm>

namespace remote::agent {
namespace {

constexpr qsizetype HashReadBytes = 1024 * 1024;
constexpr int PeerDecisionTimeoutMs = 60'000;
constexpr int TransferIdleTimeoutMs = 120'000;

QString readableFileName(const QUrl &url) {
    if (!url.isValid())
        return {};
    if (url.isLocalFile())
        return url.toLocalFile();
#if defined(Q_OS_ANDROID)
    if (url.scheme().compare(QStringLiteral("content"), Qt::CaseInsensitive) == 0)
        return url.toString(QUrl::FullyEncoded);
#endif
    return {};
}

} // namespace

AgentFileTransferController::AgentFileTransferController(AgentSessionController *sessions,
                                                         QObject *parent)
    : QObject(parent) {
    m_pump.setSingleShot(true);
    connect(&m_pump, &QTimer::timeout, this, &AgentFileTransferController::processPump);
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        setError(QStringLiteral("文件传输等待超时。"));
    });
    if (sessions) {
        connect(sessions, &AgentSessionController::authenticatedTransportReady, this,
                [this](AgentTransport *transport, AgentPeerRole, quint64) {
                    attachTransport(transport);
                });
        connect(sessions, &AgentSessionController::stateChanged, this, [this, sessions] {
            if (!sessions->active())
                attachTransport(nullptr);
        });
    }
}

AgentFileTransferController::~AgentFileTransferController() {
    if (m_destination)
        m_destination->cancelWriting();
}

bool AgentFileTransferController::available() const noexcept {
    return m_transport && m_transport->state() == AgentTransport::State::Connected;
}

bool AgentFileTransferController::busy() const noexcept {
    return m_state != Idle && m_state != Completed && m_state != Failed;
}

qreal AgentFileTransferController::progress() const noexcept {
    if (m_totalBytes == 0)
        return (m_state == Completed || m_state == AwaitingReceipt) ? 1.0 : 0.0;
    return std::clamp(static_cast<qreal>(m_transferredBytes) /
                          static_cast<qreal>(m_totalBytes),
                      0.0, 1.0);
}

QUrl AgentFileTransferController::suggestedDestination() const {
    if (m_fileName.isEmpty())
        return {};
    QString directory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (directory.isEmpty())
        directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                    QStringLiteral("/Downloads");
    if (directory.isEmpty())
        return {};
    QDir targetDirectory(directory);
    if (!targetDirectory.exists() && !targetDirectory.mkpath(QStringLiteral(".")))
        return {};
    QString candidate = targetDirectory.filePath(m_fileName);
    const QFileInfo original(candidate);
    const QString stem = original.completeBaseName().isEmpty() ? QStringLiteral("remote-file")
                                                               : original.completeBaseName();
    const QString suffix = original.suffix().isEmpty()
                               ? QString()
                               : QStringLiteral(".") + original.suffix();
    for (int copy = 1; QFileInfo::exists(candidate) && copy < 10'000; ++copy)
        candidate = targetDirectory.filePath(
            QStringLiteral("%1 (%2)%3").arg(stem).arg(copy).arg(suffix));
    return QFileInfo::exists(candidate) ? QUrl{} : QUrl::fromLocalFile(candidate);
}

void AgentFileTransferController::attachTransport(AgentTransport *transport) {
    if (m_transport == transport)
        return;
    disconnect(m_messageConnection);
    disconnect(m_stateConnection);
    disconnect(m_destroyedConnection);
    if (busy())
        setError(QStringLiteral("会话已更换，文件传输已取消。"), false);
    m_transport = transport;
    if (m_transport) {
        m_messageConnection = connect(m_transport, &AgentTransport::fileMessage, this,
                                      &AgentFileTransferController::handleMessage);
        m_stateConnection = connect(m_transport, &AgentTransport::stateChanged, this,
                                    [this](const AgentTransport::State state) {
                                        emit availableChanged();
                                        if (busy() && state != AgentTransport::State::Connected &&
                                            state != AgentTransport::State::Connecting &&
                                            state != AgentTransport::State::Gathering)
                                            setError(QStringLiteral("连接已断开，文件传输已取消。"),
                                                     false);
                                    });
        m_destroyedConnection = connect(m_transport, &QObject::destroyed, this, [this] {
            m_transport = nullptr;
            if (busy())
                setError(QStringLiteral("连接已关闭，文件传输已取消。"), false);
            emit availableChanged();
        });
    }
    emit availableChanged();
}

bool AgentFileTransferController::sendFile(const QUrl &sourceUrl) {
    const QString path = readableFileName(sourceUrl);
    if (!available()) {
        setError(QStringLiteral("请先建立 Agent 远程连接。"), false);
        return false;
    }
    if (busy()) {
        setError(QStringLiteral("已有文件正在传输。"), false);
        return false;
    }
    if (path.isEmpty()) {
        setError(QStringLiteral("文件无法读取，或超过 2 GiB 限制。"), false);
        return false;
    }

    clearTransfer();
    m_source = std::make_unique<QFile>(path);
    if (!m_source->open(QIODevice::ReadOnly)) {
        setError(QStringLiteral("无法打开要发送的文件。"), false);
        return false;
    }
    const qint64 sourceSize = m_source->size();
    QString sourceName = sourceUrl.fileName(QUrl::FullyDecoded);
    if (sourceUrl.isLocalFile()) {
        const QFileInfo info(path);
        if (!info.isFile() || !info.isReadable()) {
            setError(QStringLiteral("选择的项目不是可读文件。"), false);
            return false;
        }
        sourceName = info.fileName();
    }
    if (!AgentFileTransferProtocol::validFileName(sourceName))
        sourceName = QStringLiteral("remote-file.bin");
    if (sourceSize < 0 ||
        static_cast<std::uint64_t>(sourceSize) > AgentFileTransferProtocol::MaximumFileBytes) {
        setError(QStringLiteral("文件无法读取，或超过 2 GiB 限制。"), false);
        return false;
    }
    do {
        m_transferId = QRandomGenerator::global()->generate64();
    } while (m_transferId == 0);
    m_fileName = std::move(sourceName);
    m_totalBytes = static_cast<std::uint64_t>(sourceSize);
    m_hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    emit transferChanged();
    setState(Hashing, QStringLiteral("正在校验文件…"));
    m_pump.start(0);
    return true;
}

bool AgentFileTransferController::acceptIncomingFile(const QUrl &destinationUrl) {
    if (m_state != IncomingOffer || !m_transport)
        return false;
    const QString path = destinationUrl.isValid() && destinationUrl.isLocalFile()
                             ? destinationUrl.toLocalFile()
                             : QString{};
    if (path.isEmpty() || QFileInfo(path).isDir()) {
        setError(QStringLiteral("请选择有效的文件保存位置。"));
        return false;
    }
    m_destination = std::make_unique<QSaveFile>(path);
    if (!m_destination->open(QIODevice::WriteOnly)) {
        m_destination.reset();
        setError(QStringLiteral("无法在选定位置创建文件。"));
        return false;
    }
    m_savedPath = path;
    emit savedPathChanged();
    m_hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    if (!sendSimple(AgentFileMessageType::Accept, m_transferId)) {
        m_destination->cancelWriting();
        m_destination.reset();
        setError(QStringLiteral("无法确认接收文件。"), false);
        return false;
    }
    setState(Receiving, QStringLiteral("正在接收 %1").arg(m_fileName));
    touchTimeout(TransferIdleTimeoutMs);
    return true;
}

bool AgentFileTransferController::acceptIncomingToDownloads() {
    return acceptIncomingFile(suggestedDestination());
}

void AgentFileTransferController::rejectIncoming() {
    if (m_state != IncomingOffer)
        return;
    sendSimple(AgentFileMessageType::Reject, m_transferId);
    clearTransfer();
    setState(Idle, QStringLiteral("已拒绝接收文件。"));
}

void AgentFileTransferController::cancel() {
    if (!busy())
        return;
    const std::uint64_t id = m_transferId;
    if (m_transport && id != 0)
        sendSimple(AgentFileMessageType::Cancel, id);
    clearTransfer();
    setState(Idle, QStringLiteral("文件传输已取消。"));
}

void AgentFileTransferController::processPump() {
    if (m_state == Hashing) {
        const QByteArray block = m_source ? m_source->read(HashReadBytes) : QByteArray{};
        if (!block.isEmpty()) {
            m_hash->addData(block);
            m_transferredBytes += static_cast<std::uint64_t>(block.size());
            emit transferChanged();
            m_pump.start(0);
            return;
        }
        if (!m_source || m_source->error() != QFileDevice::NoError ||
            m_transferredBytes != m_totalBytes || !m_source->seek(0)) {
            setError(QStringLiteral("读取文件时发生错误。"));
            return;
        }
        m_expectedHash = m_hash->result();
        m_hash.reset();
        m_transferredBytes = 0;
        emit transferChanged();
        const auto message = AgentFileTransferProtocol::offer(
            m_transferId, m_fileName, m_totalBytes, m_expectedHash);
        if (!message || !m_transport || !m_transport->sendFileMessage(*message)) {
            setError(QStringLiteral("无法发送文件请求。"), false);
            return;
        }
        setState(AwaitingPeer, QStringLiteral("等待对端接收文件…"));
        touchTimeout(PeerDecisionTimeoutMs);
        return;
    }

    if (m_state != Sending || !m_source || !m_transport)
        return;
    for (int sent = 0; sent < 8; ++sent) {
        if (m_pendingChunk.isEmpty() && m_transferredBytes < m_totalBytes) {
            const auto remaining = m_totalBytes - m_transferredBytes;
            const auto wanted = static_cast<qint64>(
                std::min<std::uint64_t>(remaining, AgentFileTransferProtocol::MaximumChunkBytes));
            m_pendingChunk = m_source->read(wanted);
            if (m_pendingChunk.size() != wanted) {
                setError(QStringLiteral("发送期间读取文件失败。"));
                return;
            }
        }
        if (m_pendingChunk.isEmpty()) {
            if (!sendSimple(AgentFileMessageType::Complete, m_transferId)) {
                m_pump.start(5);
                return;
            }
            setState(AwaitingReceipt, QStringLiteral("等待对端校验并保存…"));
            touchTimeout(TransferIdleTimeoutMs);
            return;
        }
        const auto message =
            AgentFileTransferProtocol::chunk(m_transferId, m_transferredBytes, m_pendingChunk);
        if (!message || !m_transport->sendFileMessage(*message)) {
            m_pump.start(5);
            return;
        }
        m_transferredBytes += static_cast<std::uint64_t>(m_pendingChunk.size());
        m_pendingChunk.clear();
        emit transferChanged();
    }
    m_pump.start(0);
}

void AgentFileTransferController::handleMessage(const QByteArray &payload) {
    const auto message = AgentFileTransferProtocol::decode(payload);
    if (!message) {
        if (busy())
            setError(QStringLiteral("收到无效的文件传输消息。"));
        return;
    }
    if (message->type == AgentFileMessageType::Offer) {
        handleOffer(*message);
        return;
    }
    if (message->transferId != m_transferId || m_transferId == 0)
        return;
    switch (message->type) {
    case AgentFileMessageType::Accept:
        if (m_state != AwaitingPeer)
            return;
        m_timeout.stop();
        setState(Sending, QStringLiteral("正在发送 %1").arg(m_fileName));
        m_pump.start(0);
        break;
    case AgentFileMessageType::Reject:
        if (m_state == AwaitingPeer)
            setError(QStringLiteral("对端拒绝了文件。"), false);
        break;
    case AgentFileMessageType::Chunk:
        handleChunk(*message);
        break;
    case AgentFileMessageType::Complete:
        if (m_state != Receiving || m_transferredBytes != m_totalBytes || !m_destination ||
            !m_hash || m_hash->result() != m_expectedHash) {
            setError(QStringLiteral("文件校验失败，已丢弃未完整文件。"));
            return;
        }
        m_timeout.stop();
        if (!m_destination->commit()) {
            setError(QStringLiteral("文件已接收，但无法保存到选定位置。"));
            return;
        }
        m_destination.reset();
        if (!sendSimple(AgentFileMessageType::Finished, m_transferId)) {
            setError(QStringLiteral("文件已保存，但无法向对端确认。"), false);
            return;
        }
        m_hash.reset();
        setState(Completed, QStringLiteral("文件已保存：%1").arg(m_savedPath));
        break;
    case AgentFileMessageType::Finished:
        if (m_state != AwaitingReceipt)
            return;
        m_timeout.stop();
        m_source.reset();
        m_pendingChunk.clear();
        setState(Completed, QStringLiteral("文件已发送并经对端校验。"));
        break;
    case AgentFileMessageType::Cancel:
        if (busy())
            setError(QStringLiteral("对端取消了文件传输。"), false);
        break;
    case AgentFileMessageType::Offer:
        break;
    }
}

void AgentFileTransferController::handleOffer(const AgentFileMessage &message) {
    if (busy()) {
        sendSimple(AgentFileMessageType::Reject, message.transferId);
        return;
    }
    clearTransfer();
    m_transferId = message.transferId;
    m_fileName = message.fileName;
    m_totalBytes = message.fileSize;
    m_expectedHash = message.sha256;
    emit transferChanged();
    setState(IncomingOffer,
             QStringLiteral("对端希望发送文件 %1").arg(m_fileName));
    touchTimeout(PeerDecisionTimeoutMs);
}

void AgentFileTransferController::handleChunk(const AgentFileMessage &message) {
    if (m_state != Receiving || !m_destination || !m_hash ||
        message.offset != m_transferredBytes ||
        m_transferredBytes > m_totalBytes ||
        static_cast<std::uint64_t>(message.chunk.size()) > m_totalBytes - m_transferredBytes ||
        m_destination->write(message.chunk) != message.chunk.size()) {
        setError(QStringLiteral("文件分片顺序或写入失败。"));
        return;
    }
    m_hash->addData(message.chunk);
    m_transferredBytes += static_cast<std::uint64_t>(message.chunk.size());
    emit transferChanged();
    touchTimeout(TransferIdleTimeoutMs);
}

bool AgentFileTransferController::sendSimple(const AgentFileMessageType type,
                                             const std::uint64_t transferId) {
    const auto payload = AgentFileTransferProtocol::simple(type, transferId);
    return payload && m_transport && m_transport->sendFileMessage(*payload);
}

void AgentFileTransferController::setState(const State state, QString status) {
    const bool changed = m_state != state;
    m_state = state;
    if (!status.isNull() && m_status != status) {
        m_status = std::move(status);
        emit statusChanged();
    }
    if (changed)
        emit stateChanged();
}

void AgentFileTransferController::setError(QString error, const bool notifyPeer) {
    const std::uint64_t id = m_transferId;
    if (notifyPeer && m_transport && id != 0)
        sendSimple(AgentFileMessageType::Cancel, id);
    clearTransfer(true);
    if (m_error != error) {
        m_error = std::move(error);
        emit errorMessageChanged();
    }
    setState(Failed, m_error);
}

void AgentFileTransferController::clearTransfer(const bool keepResult) {
    m_pump.stop();
    m_timeout.stop();
    if (m_destination)
        m_destination->cancelWriting();
    m_destination.reset();
    m_source.reset();
    m_hash.reset();
    m_pendingChunk.clear();
    m_expectedHash.clear();
    m_transferId = 0;
    m_totalBytes = 0;
    m_transferredBytes = 0;
    m_fileName.clear();
    if (!keepResult) {
        if (!m_error.isEmpty()) {
            m_error.clear();
            emit errorMessageChanged();
        }
        if (!m_savedPath.isEmpty()) {
            m_savedPath.clear();
            emit savedPathChanged();
        }
    }
    emit transferChanged();
}

void AgentFileTransferController::touchTimeout(const int milliseconds) {
    m_timeout.start(milliseconds);
}

} // namespace remote::agent
