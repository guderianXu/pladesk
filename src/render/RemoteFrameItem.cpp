#include "render/RemoteFrameItem.h"

#include "agent/AgentRemoteRuntime.h"
#include "core/SessionController.h"
#include "render/RdpWheelInput.h"
#include "render/RemoteFrameGeometry.h"

#include <QCursor>
#include <QFocusEvent>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QLoggingCategory>
#include <QMouseEvent>
#include <QMutexLocker>
#include <QPixmap>
#include <QPointingDevice>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QTouchEvent>
#include <QWheelEvent>

extern "C" {
#include <freerdp/input.h>
}

#include <algorithm>
#include <chrono>

namespace remote {
namespace {

Q_LOGGING_CATEGORY(renderPerformanceLog, "remote.performance.render")

struct TextureDiagnostics {
    std::chrono::steady_clock::time_point intervalStart = std::chrono::steady_clock::now();
    std::chrono::nanoseconds createTime{};
    quint64 createdTextures = 0;
};

class FrameNode final : public QSGSimpleTextureNode {
  public:
    FrameNode() {
        setOwnsTexture(false);
    }

    ~FrameNode() override {
        delete texture();
    }

    void replaceTexture(QSGTexture *texture) {
        if (this->texture() == texture)
            return;
        QSGTexture *previous = this->texture();
        setTexture(texture);
        // createTextureFromImage() transfers deletion responsibility to the
        // caller. QSGSimpleTextureNode only owns the texture still attached
        // when it is destroyed; replacing it every frame otherwise retains
        // every old GPU allocation for the lifetime of the session.
        delete previous;
    }

    quint64 serial = 0;
};

quint16 pointerButtonFlag(Qt::MouseButton button) {
    switch (button) {
    case Qt::LeftButton:
        return PTR_FLAGS_BUTTON1;
    case Qt::RightButton:
        return PTR_FLAGS_BUTTON2;
    case Qt::MiddleButton:
        return PTR_FLAGS_BUTTON3;
    default:
        return 0;
    }
}

} // namespace

RemoteFrameItem::RemoteFrameItem(QQuickItem *parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    setFlag(ItemIsFocusScope, true);
    setFlag(ItemAcceptsInputMethod, true);
    setAcceptedMouseButtons(Qt::AllButtons);
    setAcceptHoverEvents(true);
    setAcceptTouchEvents(true);
    setFocus(true);
    connect(this, &QQuickItem::windowChanged, this, [this](QQuickWindow *quickWindow) {
        disconnect(m_sceneGraphConnection);
        disconnect(m_windowVisibilityConnection);
        disconnect(m_windowScreenConnection);
        if (quickWindow) {
            m_sceneGraphConnection = connect(quickWindow, &QQuickWindow::sceneGraphInitialized,
                                              this, &RemoteFrameItem::refreshPresentation,
                                              Qt::QueuedConnection);
            m_windowVisibilityConnection = connect(
                quickWindow, &QWindow::visibilityChanged, this,
                [this](QWindow::Visibility visibility) {
                    if (visibility != QWindow::Hidden && visibility != QWindow::Minimized)
                        refreshPresentation();
                }, Qt::QueuedConnection);
            m_windowScreenConnection = connect(quickWindow, &QWindow::screenChanged,
                                                this, &RemoteFrameItem::refreshPresentation,
                                                Qt::QueuedConnection);
        }
        refreshPresentation();
    });
}

void RemoteFrameItem::setSession(SessionController *session) {
    if (m_session == session)
        return;
    if (m_agentRuntime)
        setAgentRuntime(nullptr);
    if (m_session)
        disconnect(m_session, nullptr, this, nullptr);
    resetInputState();
    clearFrame();
    m_session = session;
    if (m_session) {
        connect(m_session, &SessionController::frameReady, this, &RemoteFrameItem::setFrame);
        connect(m_session, &SessionController::stateChanged, this, [this] {
            if (!m_session || m_session->state() != SessionController::State::Connected) {
                clearFrame();
                unsetCursor();
            }
        });
        connect(m_session, &SessionController::remoteCursorImage, this,
                [this](const QImage &image, int hotX, int hotY) {
                    if (!image.isNull())
                        setCursor(QCursor(QPixmap::fromImage(image), hotX, hotY));
                });
        connect(m_session, &SessionController::remoteCursorHidden, this,
                [this] { setCursor(Qt::BlankCursor); });
        connect(m_session, &SessionController::remoteCursorDefault, this,
                [this] { unsetCursor(); });
    }
    emit sessionChanged();
}

void RemoteFrameItem::setAgentRuntime(agent::AgentRemoteRuntime *runtime) {
    if (m_agentRuntime == runtime)
        return;
    if (m_session)
        setSession(nullptr);
    if (m_agentRuntime) {
        releaseAgentInput();
        disconnect(m_agentRuntime, nullptr, this, nullptr);
    }
    resetInputState();
    clearFrame();
    m_agentRuntime = runtime;
    m_agentReleaseSent = false;
    if (m_agentRuntime) {
        connect(m_agentRuntime, &agent::AgentRemoteRuntime::frameReady, this,
                [this, runtime](const QImage &frame) {
                    if (m_agentRuntime == runtime)
                        setFrame(frame);
                });
        connect(m_agentRuntime, &agent::AgentRemoteRuntime::hasFrameChanged, this, [this, runtime] {
            if (m_agentRuntime == runtime && !runtime->hasFrame())
                clearFrame();
        });
        connect(m_agentRuntime, &QObject::destroyed, this, [this, runtime] {
            if (m_agentRuntime == runtime)
                setAgentRuntime(nullptr);
        });
    }
    emit agentRuntimeChanged();
}

bool RemoteFrameItem::hasFrame() const {
    QMutexLocker lock(&m_frameMutex);
    return !m_frame.isNull();
}

QString RemoteFrameItem::rendererName() const {
    if (!window() || !window()->rendererInterface())
        return QStringLiteral("GPU 自动选择");
    using Api = QSGRendererInterface::GraphicsApi;
    switch (window()->rendererInterface()->graphicsApi()) {
    case Api::OpenGL:
        return QStringLiteral("OpenGL");
    case Api::Vulkan:
        return QStringLiteral("Vulkan");
    case Api::Metal:
        return QStringLiteral("Metal");
    case Api::Direct3D11:
        return QStringLiteral("Direct3D 11");
    case Api::Software:
        return QStringLiteral("软件渲染");
    default:
        return QStringLiteral("GPU 自动选择");
    }
}

QSGNode *RemoteFrameItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
    auto *node = static_cast<FrameNode *>(oldNode);
    QImage frame;
    quint64 serial = 0;
    {
        QMutexLocker lock(&m_frameMutex);
        frame = m_frame;
        serial = m_frameSerial;
    }

    if (frame.isNull() || !window()) {
        // A QSGSimpleTextureNode without a texture is not renderable. Returning
        // such a node is rejected by Qt's RHI renderer and can crash some
        // Vulkan drivers while a connected session is waiting for its first
        // frame. Remove the node until a real frame is available instead.
        delete node;
        return nullptr;
    }

    if (!node || node->serial != serial) {
        const bool diagnosticsEnabled = qEnvironmentVariableIsSet("REMOTE_PERF_DIAGNOSTICS");
        std::chrono::steady_clock::time_point createStarted{};
        if (diagnosticsEnabled)
            createStarted = std::chrono::steady_clock::now();
        QSGTexture *texture =
            window()->createTextureFromImage(frame, QQuickWindow::TextureIsOpaque);
        const auto createFinished = diagnosticsEnabled ? std::chrono::steady_clock::now()
                                                       : createStarted;
        if (!texture)
            return node;
        if (!node)
            node = new FrameNode;
        node->replaceTexture(texture);
        node->serial = serial;
        node->setFiltering(QSGTexture::Linear);

        if (diagnosticsEnabled) {
            static thread_local TextureDiagnostics diagnostics;
            diagnostics.createTime += createFinished - createStarted;
            ++diagnostics.createdTextures;
            const auto elapsed = createFinished - diagnostics.intervalStart;
            if (elapsed >= std::chrono::seconds{2}) {
                const double elapsedSeconds = std::chrono::duration<double>(elapsed).count();
                const double averageCreateMs =
                    diagnostics.createdTextures > 0
                        ? std::chrono::duration<double, std::milli>(diagnostics.createTime)
                                  .count() /
                              static_cast<double>(diagnostics.createdTextures)
                        : 0.0;
                qCInfo(renderPerformanceLog).nospace()
                    << "textures=" << diagnostics.createdTextures
                    << " perSecond=" << diagnostics.createdTextures / elapsedSeconds
                    << " avgCreateCallMs=" << averageCreateMs << " uploadMiBPerSecond="
                    << (static_cast<double>(frame.sizeInBytes()) * diagnostics.createdTextures) /
                           elapsedSeconds / (1024.0 * 1024.0)
                    << " size=" << frame.width() << 'x' << frame.height();
                diagnostics = {};
                diagnostics.intervalStart = createFinished;
            }
        }
    }
    // Use the same snapshot for both texture and geometry.
    const auto rect = render::fittedFrameRect(boundingRect().size(), frame.size());
    if (node->rect() != rect)
        node->setRect(rect);
    return node;
}

void RemoteFrameItem::keyPressEvent(QKeyEvent *event) {
    if (agentInputActive()) {
        m_agentReleaseSent = false;
        const auto key = agent::AgentQtInputMapper::keyInput(
            event->key(), event->modifiers(), event->nativeScanCode(), true, event->isAutoRepeat());
        // A recognized physical key is sent only as HID. Committed text is sent only for
        // unmapped/IME input, preventing duplicate printable characters.
        if (key) {
            m_agentRuntime->sendUsbHidKey(key->usage, key->modifiers,
                                          static_cast<int>(key->action));
        } else if (const auto text = agent::AgentQtInputMapper::committedText(event->text())) {
            m_agentRuntime->sendText(QString::fromUtf8(text->utf8));
        }
        event->accept();
        return;
    }
    if (!m_session || !m_session->keyboardCaptured()) {
        event->ignore();
        return;
    }
    if (event->key() == Qt::Key_Shift &&
        event->modifiers().testFlags(Qt::ControlModifier | Qt::AltModifier)) {
        m_session->setKeyboardCaptured(false);
        event->accept();
        return;
    }
    m_session->sendKey(event->key(), true, event->isAutoRepeat(), event->text());
    event->accept();
}

void RemoteFrameItem::keyReleaseEvent(QKeyEvent *event) {
    if (agentInputActive()) {
        m_agentReleaseSent = false;
        if (const auto key = agent::AgentQtInputMapper::keyInput(event->key(), event->modifiers(),
                                                                 event->nativeScanCode(), false,
                                                                 event->isAutoRepeat()))
            m_agentRuntime->sendUsbHidKey(key->usage, key->modifiers,
                                          static_cast<int>(key->action));
        event->accept();
        return;
    }
    if (!m_session || !m_session->keyboardCaptured()) {
        event->ignore();
        return;
    }
    m_session->sendKey(event->key(), false, event->isAutoRepeat(), event->text());
    event->accept();
}

void RemoteFrameItem::inputMethodEvent(QInputMethodEvent *event) {
    const QString committed = event->commitString();
    if (agentInputActive()) {
        if (!committed.isEmpty())
            m_agentRuntime->sendText(committed);
        event->accept();
        return;
    }
    if (m_session && m_session->keyboardCaptured()) {
        if (!committed.isEmpty())
            m_session->sendText(committed);
        event->accept();
        return;
    }
    event->ignore();
}

QVariant RemoteFrameItem::inputMethodQuery(const Qt::InputMethodQuery query) const {
    switch (query) {
    case Qt::ImEnabled:
        return agentInputActive() || (m_session && m_session->keyboardCaptured());
    case Qt::ImCursorRectangle:
        return QRectF(width() / 2.0, height() / 2.0, 1.0, 1.0);
    case Qt::ImCursorPosition:
    case Qt::ImAnchorPosition:
        return 0;
    case Qt::ImSurroundingText:
    case Qt::ImCurrentSelection:
        return QString{};
    default:
        return QQuickItem::inputMethodQuery(query);
    }
}

void RemoteFrameItem::mousePressEvent(QMouseEvent *event) {
    forceActiveFocus(Qt::MouseFocusReason);
    if (agentInputActive()) {
        sendPointerMove(event->position());
        const QRectF rect = frameRect();
        if (const auto point =
                agent::AgentQtInputMapper::normalizedPoint(event->position(), rect)) {
            if (const auto button = agent::AgentQtInputMapper::pointerButton(
                    event->button(), event->buttons(), true, point->x, point->y)) {
                m_agentRuntime->sendPointerButton(static_cast<int>(button->button),
                                                  static_cast<int>(button->action), button->buttons,
                                                  button->x, button->y);
                m_agentButtons = button->buttons;
            }
        }
        event->accept();
        return;
    }
    if (m_session)
        m_session->setKeyboardCaptured(true);
    sendPointerMove(event->position());
    sendMouse(event, true);
}

void RemoteFrameItem::mouseReleaseEvent(QMouseEvent *event) {
    if (agentInputActive()) {
        sendPointerMove(event->position());
        if (const auto point =
                agent::AgentQtInputMapper::normalizedPoint(event->position(), frameRect())) {
            if (const auto button = agent::AgentQtInputMapper::pointerButton(
                    event->button(), event->buttons(), false, point->x, point->y)) {
                m_agentRuntime->sendPointerButton(static_cast<int>(button->button),
                                                  static_cast<int>(button->action), button->buttons,
                                                  button->x, button->y);
                m_agentButtons = button->buttons;
            }
        }
        event->accept();
        return;
    }
    sendPointerMove(event->position());
    sendMouse(event, false);
}

void RemoteFrameItem::mouseMoveEvent(QMouseEvent *event) {
    sendPointerMove(event->position());
    event->accept();
}

void RemoteFrameItem::hoverMoveEvent(QHoverEvent *event) {
    sendPointerMove(event->position());
    event->accept();
}

void RemoteFrameItem::hoverEnterEvent(QHoverEvent *event) {
    sendPointerMove(event->position());
    event->accept();
}

void RemoteFrameItem::wheelEvent(QWheelEvent *event) {
    if (agentInputActive()) {
        const auto point =
            agent::AgentQtInputMapper::normalizedPoint(event->position(), frameRect());
        if (!point) {
            event->ignore();
            return;
        }
        if (const auto wheel = m_agentWheelMapper.consume(event->angleDelta(), event->pixelDelta(),
                                                          point->x, point->y))
            m_agentRuntime->sendWheel(wheel->horizontal, wheel->vertical, wheel->x, wheel->y);
        event->accept();
        return;
    }
    if (!m_session) {
        event->ignore();
        return;
    }

    const QPoint angleDelta = event->angleDelta();
    if (angleDelta.isNull()) {
        event->ignore();
        return;
    }

    const auto point = remotePoint(event->position());
    if (!point) {
        event->ignore();
        return;
    }

    const QPointingDevice *device = event->pointingDevice();
    const qint64 deviceId = device ? device->systemId() : 0;
    const bool accumulateMouse = device && device->type() == QInputDevice::DeviceType::Mouse;
    const QList<quint16> verticalPackets =
        m_wheelAccumulator.consume(deviceId, angleDelta.y(), false, accumulateMouse);
    const QList<quint16> horizontalPackets =
        m_wheelAccumulator.consume(deviceId, angleDelta.x(), true, accumulateMouse);

    // A fine-resolution mouse event can be intentionally retained until a
    // complete detent is available. It is still handled locally so the wheel
    // does not leak into a connection-page Flickable behind the session view.
    if (verticalPackets.isEmpty() && horizontalPackets.isEmpty()) {
        event->accept();
        return;
    }

    sendPointerMove(event->position());
    for (const quint16 flags : verticalPackets) {
        m_session->sendPointer(flags, static_cast<quint16>(point->x()),
                               static_cast<quint16>(point->y()));
    }
    for (const quint16 flags : horizontalPackets) {
        m_session->sendPointer(flags, static_cast<quint16>(point->x()),
                               static_cast<quint16>(point->y()));
    }
    event->accept();
}

void RemoteFrameItem::touchEvent(QTouchEvent *event) {
    QList<QPointF> contacts;
    if (event->type() != QEvent::TouchCancel) {
        contacts.reserve(event->points().size());
        for (const QEventPoint &point : event->points()) {
            if (point.state() != QEventPoint::State::Released)
                contacts.push_back(point.position());
        }
    }

    if (event->type() == QEvent::TouchCancel)
        sendMobilePointerActions(m_mobileGesture.cancel());
    else
        sendMobilePointerActions(m_mobileGesture.update(contacts));

    forceActiveFocus(Qt::MouseFocusReason);
    if (m_session)
        m_session->setKeyboardCaptured(true);
    event->accept();
}

void RemoteFrameItem::focusInEvent(QFocusEvent *event) {
    if (m_session)
        m_session->setKeyboardCaptured(true);
    QQuickItem::focusInEvent(event);
}

void RemoteFrameItem::focusOutEvent(QFocusEvent *event) {
    releaseAgentInput();
    resetInputState();
    QQuickItem::focusOutEvent(event);
}

void RemoteFrameItem::setFrame(const QImage &frame) {
    if (frame.isNull()) {
        // A resize/disconnect may invalidate the coordinate map while Android
        // is still delivering a touch sequence. Release any remote button
        // against the old framebuffer before dropping it.
        releaseAgentInput();
        resetInputState();
    }

    bool framePresenceChanged = false;
    {
        QMutexLocker lock(&m_frameMutex);
        framePresenceChanged = m_frame.isNull() != frame.isNull();
        m_frame = frame;
        ++m_frameSerial;
    }
    if (framePresenceChanged)
        emit hasFrameChanged();
    update();
}

void RemoteFrameItem::clearFrame() {
    setFrame({});
}

void RemoteFrameItem::refreshPresentation() {
    // Native fullscreen/restore can replace the surface or graphics resources.
    // Re-upload the retained CPU frame on the next render-thread sync, even if
    // the remote desktop is static. Never clear the frame or reset input here.
    {
        QMutexLocker lock(&m_frameMutex);
        ++m_frameSerial;
    }
    emit rendererNameChanged();
    update();
}

QRectF RemoteFrameItem::frameRect() const {
    QMutexLocker lock(&m_frameMutex);
    return render::fittedFrameRect(boundingRect().size(), m_frame.size());
}

std::optional<QPoint> RemoteFrameItem::remotePoint(const QPointF &localPoint) const {
    QMutexLocker lock(&m_frameMutex);
    return render::mapToRemotePointIfInside(localPoint, boundingRect().size(), m_frame.size());
}

void RemoteFrameItem::sendMouse(QMouseEvent *event, bool pressed) {
    if (!m_session)
        return;
    const auto point = remotePoint(event->position());
    if (!point) {
        event->ignore();
        return;
    }
    quint16 flags = pointerButtonFlag(event->button());
    if (pressed)
        flags |= PTR_FLAGS_DOWN;
    m_session->sendPointer(flags, static_cast<quint16>(point->x()),
                           static_cast<quint16>(point->y()));
    event->accept();
}

void RemoteFrameItem::sendPointerMove(const QPointF &position) {
    if (agentInputActive()) {
        m_agentReleaseSent = false;
        if (const auto point = agent::AgentQtInputMapper::normalizedPoint(position, frameRect()))
            m_agentRuntime->sendPointerMove(point->x, point->y);
        return;
    }
    if (!m_session || !m_session->active())
        return;
    const auto point = remotePoint(position);
    if (!point)
        return;
    m_session->sendPointer(PTR_FLAGS_MOVE, static_cast<quint16>(point->x()),
                           static_cast<quint16>(point->y()));
}

bool RemoteFrameItem::agentInputActive() const {
    return m_agentRuntime && m_agentRuntime->ready() && m_agentRuntime->receiving();
}

void RemoteFrameItem::releaseAgentInput() {
    if (m_agentRuntime && !m_agentReleaseSent) {
        m_agentRuntime->sendReleaseAll();
        m_agentReleaseSent = true;
    }
}

void RemoteFrameItem::resetInputState() {
    const auto cancelled = m_mobileGesture.cancel();
    if (!m_agentRuntime)
        sendMobilePointerActions(cancelled);
    m_lastMobileRemotePoint.reset();
    m_mobileLeftButtonDown = false;
    m_mobileRightButtonDown = false;
    m_agentButtons = 0;
    m_wheelAccumulator.reset();
    m_agentWheelMapper.reset();
}

void RemoteFrameItem::sendMobilePointerActions(
    const QList<render::MobilePointerGesture::Action> &actions) {
    if (agentInputActive()) {
        m_agentReleaseSent = false;
        for (const auto &action : actions) {
            const auto point =
                agent::AgentQtInputMapper::normalizedPoint(action.position, frameRect());
            if (!point)
                continue;
            using Type = render::MobilePointerGesture::ActionType;
            if (action.type == Type::Move) {
                m_agentRuntime->sendPointerMove(point->x, point->y);
            } else if (action.type == Type::Wheel) {
                m_agentRuntime->sendWheel(0, static_cast<int>(action.wheelSteps), point->x,
                                          point->y);
            } else {
                const bool right = action.type == Type::RightDown || action.type == Type::RightUp;
                const bool pressed =
                    action.type == Type::LeftDown || action.type == Type::RightDown;
                const auto button = right ? agent::AgentPointerButton::Secondary
                                          : agent::AgentPointerButton::Primary;
                const auto bit = static_cast<quint8>(1U << (static_cast<int>(button) - 1));
                if (pressed)
                    m_agentButtons |= bit;
                else
                    m_agentButtons &= static_cast<quint8>(~bit);
                m_agentRuntime->sendPointerButton(
                    static_cast<int>(button),
                    static_cast<int>(pressed ? agent::AgentButtonAction::Press
                                             : agent::AgentButtonAction::Release),
                    m_agentButtons, point->x, point->y);
            }
        }
        return;
    }
    if (!m_session || !m_session->active())
        return;

    for (const render::MobilePointerGesture::Action &action : actions) {
        auto point = remotePoint(action.position);
        if (point)
            m_lastMobileRemotePoint = point;
        quint16 flags = 0;
        using Type = render::MobilePointerGesture::ActionType;
        switch (action.type) {
        case Type::Move:
            if (!point)
                continue;
            flags = PTR_FLAGS_MOVE;
            break;
        case Type::LeftDown:
            if (!point)
                continue;
            flags = PTR_FLAGS_BUTTON1 | PTR_FLAGS_DOWN;
            m_mobileLeftButtonDown = true;
            break;
        case Type::LeftUp:
            if (!m_mobileLeftButtonDown)
                continue;
            if (!point)
                point = m_lastMobileRemotePoint;
            if (!point)
                continue;
            flags = PTR_FLAGS_BUTTON1;
            m_mobileLeftButtonDown = false;
            break;
        case Type::RightDown:
            if (!point)
                continue;
            flags = PTR_FLAGS_BUTTON2 | PTR_FLAGS_DOWN;
            m_mobileRightButtonDown = true;
            break;
        case Type::RightUp:
            if (!m_mobileRightButtonDown)
                continue;
            if (!point)
                point = m_lastMobileRemotePoint;
            if (!point)
                continue;
            flags = PTR_FLAGS_BUTTON2;
            m_mobileRightButtonDown = false;
            break;
        case Type::Wheel: {
            if (!point)
                continue;
            const QList<quint16> wheelPackets =
                render::encodeRdpWheelDelta(action.wheelSteps * 120);
            for (const quint16 wheelFlags : wheelPackets) {
                m_session->sendPointer(wheelFlags, static_cast<quint16>(point->x()),
                                       static_cast<quint16>(point->y()));
            }
            continue;
        }
        }
        m_session->sendPointer(flags, static_cast<quint16>(point->x()),
                               static_cast<quint16>(point->y()));
    }
}

} // namespace remote
