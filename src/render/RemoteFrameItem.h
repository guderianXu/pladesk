#pragma once

#include <QImage>
#include <QInputMethodEvent>
#include <QMutex>
#include <QQuickItem>
#include <QRectF>
#include <QtQml/qqmlregistration.h>

#include <optional>

#include "agent/AgentRemoteRuntime.h"
#include "core/SessionController.h"
#include "render/MobilePointerGesture.h"
#include "render/RdpWheelInput.h"
#include "agent/AgentQtInputMapper.h"

namespace remote {

class RemoteFrameItem : public QQuickItem {
    Q_OBJECT
    QML_NAMED_ELEMENT(RemoteFrame)
    Q_PROPERTY(remote::SessionController *session READ session WRITE setSession NOTIFY sessionChanged)
    Q_PROPERTY(remote::agent::AgentRemoteRuntime *agentRuntime READ agentRuntime WRITE setAgentRuntime NOTIFY agentRuntimeChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY hasFrameChanged)
    Q_PROPERTY(QString rendererName READ rendererName NOTIFY rendererNameChanged)

public:
    explicit RemoteFrameItem(QQuickItem *parent = nullptr);

    [[nodiscard]] SessionController *session() const { return m_session; }
    void setSession(SessionController *session);
    [[nodiscard]] agent::AgentRemoteRuntime *agentRuntime() const { return m_agentRuntime; }
    void setAgentRuntime(agent::AgentRemoteRuntime *runtime);
    [[nodiscard]] bool hasFrame() const;
    [[nodiscard]] QString rendererName() const;

signals:
    void sessionChanged();
    void agentRuntimeChanged();
    void hasFrameChanged();
    void rendererNameChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    [[nodiscard]] QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void hoverEnterEvent(QHoverEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void touchEvent(QTouchEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private slots:
    void setFrame(const QImage &frame);
    void clearFrame();
    void refreshPresentation();

private:
    [[nodiscard]] QRectF frameRect() const;
    [[nodiscard]] std::optional<QPoint> remotePoint(const QPointF &localPoint) const;
    void sendMouse(QMouseEvent *event, bool pressed);
    void sendPointerMove(const QPointF &position);
    void sendMobilePointerActions(
        const QList<render::MobilePointerGesture::Action> &actions);
    [[nodiscard]] bool agentInputActive() const;
    void releaseAgentInput();
    void resetInputState();

    SessionController *m_session = nullptr;
    agent::AgentRemoteRuntime *m_agentRuntime = nullptr;
    mutable QMutex m_frameMutex;
    QImage m_frame;
    quint64 m_frameSerial = 0;
    QMetaObject::Connection m_sceneGraphConnection;
    QMetaObject::Connection m_windowVisibilityConnection;
    QMetaObject::Connection m_windowScreenConnection;
    render::MobilePointerGesture m_mobileGesture;
    render::RdpWheelAccumulator m_wheelAccumulator;
    agent::AgentQtWheelMapper m_agentWheelMapper;
    std::optional<QPoint> m_lastMobileRemotePoint;
    bool m_mobileLeftButtonDown = false;
    bool m_mobileRightButtonDown = false;
    quint8 m_agentButtons = 0;
    bool m_agentReleaseSent = false;
};

} // namespace remote
