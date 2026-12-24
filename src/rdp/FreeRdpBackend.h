#pragma once

#include "core/ConnectionRequest.h"
#include "core/ClipboardPayload.h"
#include "rdp/RdpInputFocus.h"
#include "rdp/RdpClipboardPasteGate.h"

#include <QImage>
#include <QObject>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

extern "C" {
#include <freerdp/altsec.h>
#include <freerdp/update.h>
#include <winpr/wtypes.h>
}

struct rdp_context;
typedef struct rdp_context rdpContext;
struct rdp_gdi;
typedef struct rdp_gdi rdpGdi;
struct rdp_freerdp;
typedef struct rdp_freerdp freerdp;

namespace remote {

class SessionControllerTest;

class WorkerStopToken final {
public:
    WorkerStopToken() = default;
    explicit WorkerStopToken(const std::atomic_bool *requested) : m_requested(requested) {}

    [[nodiscard]] bool stop_requested() const noexcept
    {
        return m_requested && m_requested->load(std::memory_order_acquire);
    }

private:
    const std::atomic_bool *m_requested = nullptr;
};

class FreeRdpBackend final : public QObject {
    Q_OBJECT

public:
    explicit FreeRdpBackend(QObject *parent = nullptr);
    ~FreeRdpBackend() override;

    void connectTo(ConnectionRequest request, quint64 attemptId,
                   ClipboardPayload initialClipboard);
    void disconnectFromHost();
    void answerCertificate(bool accept);
    [[nodiscard]] bool running() const { return m_running.load(); }

    void sendKey(int qtKey, bool pressed, bool autoRepeat, const QString &text,
                 quint64 attemptId);
    void sendPointer(quint16 flags, quint16 x, quint16 y, quint64 attemptId);
    void notifyLocalFocusIn(quint64 attemptId);
    void setLocalClipboard(ClipboardPayload payload, quint64 attemptId);
    [[nodiscard]] std::optional<ClipboardPayload> localClipboard(quint64 attemptId);
    void requestResize(quint32 width, quint32 height, quint32 desktopScaleFactor,
                       quint64 attemptId);
    [[nodiscard]] QImage takeLatestFrame(quint64 attemptId);

    // Called by FreeRDP channel callbacks after a complete decoded graphics
    // frame has been composited into the software GDI buffer.
    void publishFrame(rdpGdi *gdi, quint64 attemptId);

signals:
    void connected(quint64 attemptId);
    void reconnecting(quint64 attemptId, quint32 currentAttempt, quint32 maximumAttempts);
    void reconnected(quint64 attemptId);
    void disconnected(quint64 attemptId);
    void failed(quint64 attemptId, const QString &message);
    void frameAvailable(quint64 attemptId);
    void framebufferReset(quint64 attemptId, quint32 width, quint32 height);
    void resizeFailed(quint64 attemptId, const QString &message);
    void remoteClipboard(quint64 attemptId, const remote::ClipboardPayload &payload);
    void remoteCursorImage(quint64 attemptId, const QImage &image,
                           int hotX, int hotY);
    void remoteCursorHidden(quint64 attemptId);
    void remoteCursorDefault(quint64 attemptId);
    void networkMetrics(quint64 attemptId, quint32 roundTripMilliseconds,
                        quint32 bandwidthKilobitsPerSecond);
    void certificateRequested(quint64 attemptId, const QString &host,
                              quint16 port, const QString &fingerprint, bool changed);

private:
    friend class SessionControllerTest;

    enum class InputKind { Focus, Key, Pointer, Resize, Clipboard };
    struct InputEvent {
        InputKind kind = InputKind::Key;
        int qtKey = 0;
        bool pressed = false;
        bool autoRepeat = false;
        bool bypassPasteGate = false;
        QString text;
        quint16 pointerFlags = 0;
        quint16 x = 0;
        quint16 y = 0;
        quint32 width = 0;
        quint32 height = 0;
        quint32 desktopScaleFactor = 100;
        quint64 attemptId = 0;
    };

    void run(ConnectionRequest request, quint64 attemptId, WorkerStopToken stopToken);
    void processInput(rdpContext *context);
    void resetPublishedFrame(quint64 attemptId, quint32 width, quint32 height);
    void flushFallbackFrame(rdpContext *context);
    void clearPendingIoForReconnect(quint64 attemptId);
    void clearLocalClipboard();
    void requestWorkerStop();
    void clearActiveContext(rdpContext *context);
    [[nodiscard]] bool activateInputSession(rdpInput *input, quint64 attemptId);
    int waitForCertificate(const QByteArray &certificate, const QString &host, quint16 port,
                           bool changed, quint64 attemptId, WorkerStopToken stopToken);

    static int preConnect(freerdp *instance);
    static int postConnect(freerdp *instance);
    static void postDisconnect(freerdp *instance);
    static void postFinalDisconnect(freerdp *instance);
    static SSIZE_T reconnectRetryDialog(freerdp *instance, const char *what,
                                        size_t currentAttempt, void *userData);
    static int reconnectWait(freerdp *instance);
    static int desktopResize(rdpContext *context);
    static int endPaint(rdpContext *context);
    static int surfaceFrameMarker(rdpContext *context, const SURFACE_FRAME_MARKER *marker);
    static int frameMarker(rdpContext *context, const FRAME_MARKER_ORDER *marker);
    static int verifyCertificate(freerdp *instance, const unsigned char *data, size_t length,
                                 const char *hostname, quint16 port, DWORD flags);

    static quint32 scanCodeForQtKey(int qtKey);

    std::thread m_worker;
    std::atomic_bool m_stopRequested = false;
    std::atomic_bool m_running = false;
    std::atomic_bool m_acceptingInput = false;
    std::atomic_uint64_t m_inputAttemptId = 0;
    RdpFocusInSender m_focusInSender = &freerdp_input_send_focus_in_event;
    std::atomic_bool m_acceptingFrames = false;
    std::atomic_uint64_t m_frameGeneration = 0;
    void *m_inputWakeEvent = nullptr;

    std::mutex m_contextMutex;
    rdpContext *m_activeContext = nullptr;

    std::mutex m_inputMutex;
    std::deque<InputEvent> m_inputQueue;
    std::deque<InputEvent> m_deferredPasteInput;
    RdpClipboardPasteGate m_pasteGate;

    std::mutex m_certificateMutex;
    std::condition_variable m_certificateCondition;
    std::optional<bool> m_certificateAnswer;

    std::mutex m_clipboardMutex;
    ClipboardPayload m_localClipboard;
    quint64 m_localClipboardAttemptId = 0;

    std::mutex m_frameMutex;
    QImage m_latestFrame;
    quint64 m_latestFrameAttemptId = 0;
    bool m_frameNotificationPending = false;
};

} // namespace remote
