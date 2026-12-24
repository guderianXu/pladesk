#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>

class QQuickWindow;

namespace remote::platform {

// Observe native presentation from the GUI thread. Recover only the Qt 6.4
// Wayland/Vulkan fullscreen exposure stall, never hidden/background windows.
class WindowPresentationGuard final : public QObject {
    Q_OBJECT
  public:
    explicit WindowPresentationGuard(QQuickWindow *window);
    static bool supportsRecovery();

  signals:
    void recoveryRequested();

  protected:
    bool eventFilter(QObject *object, QEvent *event) override;

  private:
    void arm();
    void inspect();
    void report(const char *reason) const;
    QPointer<QQuickWindow> m_window;
    QTimer m_timer;
    QElapsedTimer m_transition;
    QElapsedTimer m_unexposed;
    QElapsedTimer m_geometryMismatch;
    int m_attempts = 0;
    int m_geometryAttempts = 0;
    bool m_geometryRecoveryPending = false;
};

} // namespace remote::platform
