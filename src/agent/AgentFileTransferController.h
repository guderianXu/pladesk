#pragma once

#include "agent/AgentFileTransferProtocol.h"

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace remote::agent {

class AgentSessionController;
class AgentTransport;

class AgentFileTransferController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool incomingPending READ incomingPending NOTIFY stateChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY transferChanged)
    Q_PROPERTY(quint64 totalBytes READ totalBytes NOTIFY transferChanged)
    Q_PROPERTY(quint64 transferredBytes READ transferredBytes NOTIFY transferChanged)
    Q_PROPERTY(qreal progress READ progress NOTIFY transferChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString savedPath READ savedPath NOTIFY savedPathChanged)
    Q_PROPERTY(QUrl suggestedDestination READ suggestedDestination NOTIFY transferChanged)

  public:
    enum State {
        Idle,
        Hashing,
        AwaitingPeer,
        Sending,
        AwaitingReceipt,
        IncomingOffer,
        Receiving,
        Completed,
        Failed,
    };
    Q_ENUM(State)

    explicit AgentFileTransferController(AgentSessionController *sessions = nullptr,
                                         QObject *parent = nullptr);
    ~AgentFileTransferController() override;

    [[nodiscard]] State state() const noexcept { return m_state; }
    [[nodiscard]] bool available() const noexcept;
    [[nodiscard]] bool busy() const noexcept;
    [[nodiscard]] bool incomingPending() const noexcept { return m_state == IncomingOffer; }
    [[nodiscard]] QString fileName() const { return m_fileName; }
    [[nodiscard]] quint64 totalBytes() const noexcept { return m_totalBytes; }
    [[nodiscard]] quint64 transferredBytes() const noexcept { return m_transferredBytes; }
    [[nodiscard]] qreal progress() const noexcept;
    [[nodiscard]] QString status() const { return m_status; }
    [[nodiscard]] QString errorMessage() const { return m_error; }
    [[nodiscard]] QString savedPath() const { return m_savedPath; }
    [[nodiscard]] QUrl suggestedDestination() const;

    Q_INVOKABLE bool sendFile(const QUrl &source);
    Q_INVOKABLE bool acceptIncomingFile(const QUrl &destination);
    Q_INVOKABLE bool acceptIncomingToDownloads();
    Q_INVOKABLE void rejectIncoming();
    Q_INVOKABLE void cancel();

    // C++ handoff and test seam. QML cannot invoke this method.
    void attachTransport(AgentTransport *transport);

  signals:
    void stateChanged();
    void availableChanged();
    void transferChanged();
    void statusChanged();
    void errorMessageChanged();
    void savedPathChanged();

  private:
    void processPump();
    void handleMessage(const QByteArray &payload);
    void handleOffer(const AgentFileMessage &message);
    void handleChunk(const AgentFileMessage &message);
    bool sendSimple(AgentFileMessageType type, std::uint64_t transferId);
    void setState(State state, QString status = {});
    void setError(QString error, bool notifyPeer = true);
    void clearTransfer(bool keepResult = false);
    void touchTimeout(int milliseconds);

    QPointer<AgentTransport> m_transport;
    QMetaObject::Connection m_messageConnection;
    QMetaObject::Connection m_stateConnection;
    QMetaObject::Connection m_destroyedConnection;
    QTimer m_pump;
    QTimer m_timeout;
    std::unique_ptr<QFile> m_source;
    std::unique_ptr<QSaveFile> m_destination;
    std::unique_ptr<QCryptographicHash> m_hash;
    QByteArray m_expectedHash;
    QByteArray m_pendingChunk;
    QString m_fileName;
    QString m_status;
    QString m_error;
    QString m_savedPath;
    std::uint64_t m_transferId = 0;
    std::uint64_t m_totalBytes = 0;
    std::uint64_t m_transferredBytes = 0;
    State m_state = Idle;
};

} // namespace remote::agent
