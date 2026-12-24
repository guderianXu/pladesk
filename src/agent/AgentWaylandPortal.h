#pragma once

#include "agent/AgentInputProtocol.h"

#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <memory>

namespace remote::agent {

class AgentScreenCapture;
class AgentWaylandEisInput;
class AgentWaylandPipeWireCapture;

// Owns one combined org.freedesktop.portal.RemoteDesktop + ScreenCast session.
// It is deliberately activated only after an authenticated controlled-side
// handoff, so enrolling or idling a computer never opens a permission prompt.
class AgentWaylandPortal final : public QObject {
    Q_OBJECT

  public:
    enum class SourceMode : std::uint8_t { PhysicalMonitor, VirtualMonitor };

    static AgentWaylandPortal &instance();

    [[nodiscard]] static bool shouldUse() noexcept;
    [[nodiscard]] static uint availableSourceTypes();
    [[nodiscard]] static bool virtualDisplayAvailable();
    // Chooses a physical source when an output exists and automatically falls
    // back to a compositor-created virtual monitor if the physical stream is
    // unavailable or disappears. This still requires a logged-in Wayland
    // user session with a working Portal.
    [[nodiscard]] bool startAutomatic(QSize fallbackVirtualSize = QSize(1920, 1080),
                                      int maxFps = 60, QString *error = nullptr);
    [[nodiscard]] bool start(SourceMode mode = SourceMode::PhysicalMonitor,
                             QSize requestedVirtualSize = {}, int maxFps = 60,
                             QString *error = nullptr);
    void stop();

    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] SourceMode sourceMode() const noexcept;
    [[nodiscard]] QSize streamSize() const noexcept;
    [[nodiscard]] QImage latestFrame(std::uint64_t *generation = nullptr) const;
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] bool inject(const AgentInputMessage &message, QString *error = nullptr);

  signals:
    void diagnostic(const QString &message);
    void sourceStateChanged(bool ready, bool virtualDisplay, const QString &error);

  private slots:
    void onPortalResponse(uint response, const QVariantMap &results);

  private:
    friend class AgentWaylandPipeWireCapture;
    AgentWaylandPortal();
    ~AgentWaylandPortal() override;

    enum class Stage : std::uint8_t {
        Idle,
        Creating,
        SelectingDevices,
        SelectingSources,
        Starting,
        Active,
        Failed,
    };

    void request(const QString &interfaceName, const QString &method,
                 const QVariantList &arguments, Stage stage);
    [[nodiscard]] QString nextToken(const QString &prefix);
    [[nodiscard]] QString requestPathFor(const QString &token) const;
    [[nodiscard]] bool openPipeWire(uint nodeId, QString *error);
    [[nodiscard]] bool openEis(QString *error);
    void updateNegotiatedStreamSize(QSize size);
    void handlePipeWireFailure(QString error);
    [[nodiscard]] bool startInternal(SourceMode mode, QSize requestedVirtualSize,
                                     int maxFps, bool automaticVirtualFallback,
                                     QSize fallbackVirtualSize, QString *error);
    [[nodiscard]] bool tryAutomaticVirtualFallback(const QString &reason);
    void fail(QString error);
    void closePortalSession();

    Stage m_stage = Stage::Idle;
    QString m_sessionHandle;
    QString m_requestPath;
    QString m_status;
    QString m_restoreToken;
    QString m_currentToken;
    uint m_streamNodeId = 0;
    QSize m_streamSize;
    QSize m_requestedVirtualSize;
    int m_requestedMaxFps = 60;
    uint m_grantedDevices = 0;
    SourceMode m_sourceMode = SourceMode::PhysicalMonitor;
    QSize m_fallbackVirtualSize{1920, 1080};
    int m_fallbackMaxFps = 60;
    bool m_automaticVirtualFallback = false;
    std::uint64_t m_tokenCounter = 0;
    std::unique_ptr<AgentWaylandPipeWireCapture> m_pipeWire;
    std::unique_ptr<AgentWaylandEisInput> m_eis;
    bool m_useEis = false;
};

[[nodiscard]] std::shared_ptr<const AgentScreenCapture> createAgentWaylandPortalCapture();

} // namespace remote::agent
