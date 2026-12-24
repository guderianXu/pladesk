#pragma once

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>

#include <memory>

class QEvent;
class QWindow;

namespace remote {

class WaylandShortcutInhibitor;

// Owns the native keyboard grab used while a remote desktop has input focus.
// X11 events stay on Qt's own XCB connection, so Qt Quick continues to receive
// normal QKeyEvents while desktop-environment shortcuts are suppressed.
class KeyboardCapture final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(bool supported READ supported CONSTANT)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    explicit KeyboardCapture(QObject *parent = nullptr);
    ~KeyboardCapture() override;

    [[nodiscard]] bool active() const { return m_active; }
    [[nodiscard]] bool supported() const;
    [[nodiscard]] QString error() const { return m_error; }

    Q_INVOKABLE bool capture(QWindow *window);
    Q_INVOKABLE void release();

    // Emits a complete Meta+D press/release sequence. This remains useful on
    // Wayland, where a normal client cannot obtain a compositor-wide grab.
    Q_INVOKABLE void sendWinD();

signals:
    void activeChanged();
    void errorChanged();
    void releaseShortcutTriggered();
    void keyEvent(int qtKey, bool pressed, bool autoRepeat, const QString &text);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class WaylandShortcutInhibitor;

    void setActive(bool active);
    void setError(const QString &error);

    QPointer<QWindow> m_window;
    QMetaObject::Connection m_windowDestroyedConnection;
    std::unique_ptr<WaylandShortcutInhibitor> m_wayland;
    quintptr m_nativeConnection = 0;
    quintptr m_nativeWindow = 0;
    bool m_active = false;
    QString m_error;
};

} // namespace remote
