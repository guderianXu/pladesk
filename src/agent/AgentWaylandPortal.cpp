#include "agent/AgentWaylandPortal.h"

#include "agent/AgentWaylandHeadlessPolicy.h"
#include "agent/AgentWaylandTextInput.h"

#include "agent/AgentScreenCapture.h"
#include "agent/AgentLinuxInputCodes.h"
#include "agent/AgentSessionProtocol.h"
#include "agent/AgentWaylandEisInput.h"
#include "agent/AgentWaylandPipeWireCapture.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QGuiApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QScreen>
#include <QSettings>
#include <QSocketNotifier>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVector>

#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/video/raw.h>
#include <spa/pod/builder.h>

#include <linux/input-event-codes.h>

#if defined(REMOTE_HAS_LIBEI)
#include <libei.h>
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include <unistd.h>

namespace remote::agent {
namespace {

constexpr auto PortalService = "org.freedesktop.portal.Desktop";
constexpr auto PortalPath = "/org/freedesktop/portal/desktop";
constexpr auto RemoteDesktopInterface = "org.freedesktop.portal.RemoteDesktop";
constexpr auto ScreenCastInterface = "org.freedesktop.portal.ScreenCast";
constexpr auto RequestInterface = "org.freedesktop.portal.Request";
constexpr auto SessionInterface = "org.freedesktop.portal.Session";

constexpr uint PortalDeviceKeyboard = 1U;
constexpr uint PortalDevicePointer = 2U;
constexpr uint PortalSourceMonitor = 1U;
constexpr uint PortalSourceVirtual = 4U;
constexpr uint PortalCursorEmbedded = 2U;

[[nodiscard]] QString portalSenderName() {
    QString sender = QDBusConnection::sessionBus().baseService();
    if (sender.startsWith(QLatin1Char(':')))
        sender.remove(0, 1);
    return sender.replace(QLatin1Char('.'), QLatin1Char('_'));
}

[[nodiscard]] bool parseFirstStream(const QVariant &value, uint *nodeId, QSize *logicalSize) {
    if (!nodeId || !logicalSize)
        return false;
    const QDBusArgument argument = qvariant_cast<QDBusArgument>(value);
    if (argument.currentType() != QDBusArgument::ArrayType)
        return false;
    argument.beginArray();
    if (argument.atEnd()) {
        argument.endArray();
        return false;
    }
    QVariantMap properties;
    argument.beginStructure();
    argument >> *nodeId >> properties;
    argument.endStructure();
    argument.endArray();
    const QVariant sizeValue = properties.value(QStringLiteral("size"));
    const QDBusArgument sizeArgument = qvariant_cast<QDBusArgument>(sizeValue);
    if (sizeArgument.currentType() == QDBusArgument::StructureType) {
        int width = 0;
        int height = 0;
        sizeArgument.beginStructure();
        sizeArgument >> width >> height;
        sizeArgument.endStructure();
        if (width > 0 && height > 0)
            *logicalSize = QSize(width, height);
    }
    return *nodeId != 0;
}

} // namespace

class WaylandPortalCaptureSource final : public AgentScreenCaptureSource {
  public:
    bool hasGuiApplication() const override {
        return qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr;
    }
    bool isGuiThread() const override {
        const auto *application = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
        return application && QThread::currentThread() == application->thread();
    }
    QString platformName() const override { return QStringLiteral("wayland-portal"); }
    int screenCount() const override { return 1; }
    QScreen *screenAt(int index) const override {
        return index == 0 ? QGuiApplication::primaryScreen() : nullptr;
    }
    QPixmap grabDesktop(QScreen *) const override { return {}; }
    bool grabDesktopImage(QScreen *, QImage *output) const override {
        if (!output)
            return true;
        std::uint64_t generation = 0;
        const QImage image = AgentWaylandPortal::instance().latestFrame(&generation);
        m_unchanged = !image.isNull() && generation == m_generation;
        m_generation = generation;
        *output = image;
        return true;
    }
    bool lastCaptureUnchanged() const override { return m_unchanged; }

  private:
    mutable std::uint64_t m_generation = 0;
    mutable bool m_unchanged = false;
};

AgentWaylandPortal &AgentWaylandPortal::instance() {
    static AgentWaylandPortal portal;
    return portal;
}

AgentWaylandPortal::AgentWaylandPortal()
    : m_pipeWire(std::make_unique<AgentWaylandPipeWireCapture>(this)),
      m_eis(std::make_unique<AgentWaylandEisInput>(this)) {}
AgentWaylandPortal::~AgentWaylandPortal() { stop(); }

bool AgentWaylandPortal::shouldUse() noexcept {
    return qEnvironmentVariable("XDG_SESSION_TYPE").compare(QStringLiteral("wayland"),
                                                              Qt::CaseInsensitive) == 0 ||
           qEnvironmentVariableIsSet("WAYLAND_DISPLAY");
}

uint AgentWaylandPortal::availableSourceTypes() {
    if (!shouldUse())
        return 0;
    QDBusMessage message = QDBusMessage::createMethodCall(
        QString::fromLatin1(PortalService), QString::fromLatin1(PortalPath),
        QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    message.setArguments({QString::fromLatin1(ScreenCastInterface),
                          QStringLiteral("AvailableSourceTypes")});
    const QDBusMessage reply = QDBusConnection::sessionBus().call(message, QDBus::Block, 1000);
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty())
        return 0;
    const QVariant value = reply.arguments().constFirst();
    return value.canConvert<QDBusVariant>() ? value.value<QDBusVariant>().variant().toUInt()
                                            : value.toUInt();
}

bool AgentWaylandPortal::virtualDisplayAvailable() {
    return (availableSourceTypes() & PortalSourceVirtual) != 0;
}

bool AgentWaylandPortal::startAutomatic(QSize fallbackVirtualSize, const int maxFps,
                                        QString *error) {
    if (!fallbackVirtualSize.isValid())
        fallbackVirtualSize = QSize(1920, 1080);
    const uint sourceTypes = availableSourceTypes();
    const bool hasPhysicalOutput = !QGuiApplication::screens().isEmpty();
    const SourceMode mode = AgentWaylandHeadlessPolicy::shouldStartVirtual(
                                hasPhysicalOutput, sourceTypes)
                                ? SourceMode::VirtualMonitor
                                : SourceMode::PhysicalMonitor;
    return startInternal(mode, mode == SourceMode::VirtualMonitor ? fallbackVirtualSize : QSize{},
                         maxFps, true, fallbackVirtualSize, error);
}

bool AgentWaylandPortal::start(const SourceMode mode, QSize requestedVirtualSize,
                               const int maxFps, QString *error) {
    const QSize fallbackSize = requestedVirtualSize.isValid()
                                   ? requestedVirtualSize : QSize(1920, 1080);
    return startInternal(mode, requestedVirtualSize, maxFps, false, fallbackSize, error);
}

bool AgentWaylandPortal::startInternal(const SourceMode mode, QSize requestedVirtualSize,
                                       const int maxFps,
                                       const bool automaticVirtualFallback,
                                       QSize fallbackVirtualSize, QString *error) {
    if (mode == SourceMode::PhysicalMonitor)
        requestedVirtualSize = {};
    if (!fallbackVirtualSize.isValid())
        fallbackVirtualSize = QSize(1920, 1080);
    if (mode == SourceMode::VirtualMonitor &&
        (requestedVirtualSize.width() < AgentSessionProtocol::MinimumDimension ||
         requestedVirtualSize.height() < AgentSessionProtocol::MinimumDimension ||
         requestedVirtualSize.width() > AgentSessionProtocol::MaximumDimension ||
         requestedVirtualSize.height() > AgentSessionProtocol::MaximumDimension)) {
        const QString message = QStringLiteral("虚拟显示器分辨率超出支持范围。");
        if (error) *error = message;
        return false;
    }
    if (maxFps < 1 || maxFps > AgentSessionProtocol::MaximumFps) {
        const QString message = QStringLiteral("虚拟显示器帧率超出支持范围。");
        if (error) *error = message;
        return false;
    }
    if ((m_stage == Stage::Active ||
         (m_stage >= Stage::Creating && m_stage <= Stage::Starting)) &&
        m_sourceMode == mode && m_requestedVirtualSize == requestedVirtualSize &&
        m_requestedMaxFps == maxFps) {
        m_automaticVirtualFallback = automaticVirtualFallback;
        m_fallbackVirtualSize = fallbackVirtualSize;
        m_fallbackMaxFps = maxFps;
        return true;
    }
    if (!shouldUse()) {
        const QString message = QStringLiteral("当前不是 Wayland 会话。");
        if (error) *error = message;
        return false;
    }
    if (mode == SourceMode::VirtualMonitor && !virtualDisplayAvailable()) {
        const QString message = QStringLiteral("当前 Wayland 门户不支持创建虚拟显示器。");
        if (error) *error = message;
        return false;
    }
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        const QString message = QStringLiteral("无法连接用户会话 D-Bus，Wayland 门户不可用。");
        if (error) *error = message;
        return false;
    }
    stop();
    m_automaticVirtualFallback = automaticVirtualFallback;
    m_fallbackVirtualSize = fallbackVirtualSize;
    m_fallbackMaxFps = maxFps;
    m_sourceMode = mode;
    m_requestedVirtualSize = requestedVirtualSize;
    m_requestedMaxFps = maxFps;
    QSettings settings;
    const QString restoreKey = mode == SourceMode::VirtualMonitor
                                   ? QStringLiteral("agent/waylandVirtualRestoreToken")
                                   : QStringLiteral("agent/waylandPortalRestoreToken");
    m_restoreToken = settings.value(restoreKey).toString();
    m_status = mode == SourceMode::VirtualMonitor
                   ? QStringLiteral("正在创建 Wayland 虚拟显示器并请求输入权限…")
                   : QStringLiteral("正在请求 Wayland 屏幕和输入权限…");
    const QString handleToken = nextToken(QStringLiteral("request"));
    const QString sessionToken = nextToken(QStringLiteral("session"));
    QVariantMap options{{QStringLiteral("handle_token"), handleToken},
                        {QStringLiteral("session_handle_token"), sessionToken}};
    request(QString::fromLatin1(RemoteDesktopInterface), QStringLiteral("CreateSession"),
            {options}, Stage::Creating);
    return m_stage != Stage::Failed;
}

void AgentWaylandPortal::stop() {
    auto bus = QDBusConnection::sessionBus();
    if (!m_requestPath.isEmpty())
        bus.disconnect(QString::fromLatin1(PortalService), m_requestPath,
                       QString::fromLatin1(RequestInterface), QStringLiteral("Response"), this,
                       SLOT(onPortalResponse(uint,QVariantMap)));
    m_requestPath.clear();
    if (m_eis)
        m_eis->stop();
    m_useEis = false;
    if (m_pipeWire)
        m_pipeWire->stop();
    closePortalSession();
    m_sessionHandle.clear();
    m_streamNodeId = 0;
    m_streamSize = {};
    m_grantedDevices = 0;
    m_stage = Stage::Idle;
    m_status.clear();
    m_automaticVirtualFallback = false;
    m_fallbackVirtualSize = QSize(1920, 1080);
    m_fallbackMaxFps = 60;
}

bool AgentWaylandPortal::active() const noexcept { return m_stage == Stage::Active; }

AgentWaylandPortal::SourceMode AgentWaylandPortal::sourceMode() const noexcept {
    return m_sourceMode;
}

QSize AgentWaylandPortal::streamSize() const noexcept { return m_streamSize; }

QImage AgentWaylandPortal::latestFrame(std::uint64_t *generation) const {
    return m_pipeWire ? m_pipeWire->latest(generation) : QImage{};
}

QString AgentWaylandPortal::statusText() const { return m_status; }

QString AgentWaylandPortal::nextToken(const QString &prefix) {
    return prefix + QString::number(++m_tokenCounter) +
           QUuid::createUuid().toString(QUuid::Id128).left(12);
}

QString AgentWaylandPortal::requestPathFor(const QString &token) const {
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
        .arg(portalSenderName(), token);
}

void AgentWaylandPortal::request(const QString &interfaceName, const QString &method,
                                 const QVariantList &arguments, const Stage stage) {
    auto bus = QDBusConnection::sessionBus();
    if (!m_requestPath.isEmpty())
        bus.disconnect(QString::fromLatin1(PortalService), m_requestPath,
                       QString::fromLatin1(RequestInterface), QStringLiteral("Response"), this,
                       SLOT(onPortalResponse(uint,QVariantMap)));
    const QVariantMap options = arguments.isEmpty() ? QVariantMap{} : arguments.constLast().toMap();
    m_currentToken = options.value(QStringLiteral("handle_token")).toString();
    m_requestPath = requestPathFor(m_currentToken);
    m_stage = stage;
    if (!bus.connect(QString::fromLatin1(PortalService), m_requestPath,
                     QString::fromLatin1(RequestInterface), QStringLiteral("Response"), this,
                     SLOT(onPortalResponse(uint,QVariantMap)))) {
        fail(QStringLiteral("无法监听 Wayland 门户授权结果。"));
        return;
    }
    QDBusMessage message = QDBusMessage::createMethodCall(
        QString::fromLatin1(PortalService), QString::fromLatin1(PortalPath), interfaceName, method);
    message.setArguments(arguments);
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher *finished) {
                const QDBusPendingReply<QDBusObjectPath> reply = *finished;
                if (reply.isError() && m_stage != Stage::Failed)
                    fail(QStringLiteral("Wayland 门户调用失败：%1").arg(reply.error().message()));
                finished->deleteLater();
            });
}

void AgentWaylandPortal::onPortalResponse(const uint response, const QVariantMap &results) {
    auto bus = QDBusConnection::sessionBus();
    bus.disconnect(QString::fromLatin1(PortalService), m_requestPath,
                   QString::fromLatin1(RequestInterface), QStringLiteral("Response"), this,
                   SLOT(onPortalResponse(uint,QVariantMap)));
    m_requestPath.clear();
    if (response != 0) {
        if (response != 1 && QGuiApplication::screens().isEmpty() &&
            tryAutomaticVirtualFallback(
                QStringLiteral("Wayland 门户没有可选择的物理显示器。"))) {
            return;
        }
        fail(response == 1 ? QStringLiteral("用户取消了 Wayland 屏幕共享授权。")
                           : QStringLiteral("Wayland 桌面门户拒绝了屏幕或输入权限。"));
        return;
    }

    if (m_stage == Stage::Creating) {
        m_sessionHandle = results.value(QStringLiteral("session_handle")).value<QDBusObjectPath>().path();
        if (m_sessionHandle.isEmpty()) {
            fail(QStringLiteral("Wayland 门户没有返回有效会话。"));
            return;
        }
        const QString token = nextToken(QStringLiteral("devices"));
        QVariantMap options{{QStringLiteral("handle_token"), token},
                            {QStringLiteral("types"), PortalDeviceKeyboard | PortalDevicePointer},
                            {QStringLiteral("persist_mode"), 2U}};
        if (!m_restoreToken.isEmpty())
            options.insert(QStringLiteral("restore_token"), m_restoreToken);
        request(QString::fromLatin1(RemoteDesktopInterface), QStringLiteral("SelectDevices"),
                {QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), options},
                Stage::SelectingDevices);
        return;
    }
    if (m_stage == Stage::SelectingDevices) {
        const QString token = nextToken(QStringLiteral("sources"));
        const uint sourceType = m_sourceMode == SourceMode::VirtualMonitor
                                    ? PortalSourceVirtual
                                    : PortalSourceMonitor;
        QVariantMap options{{QStringLiteral("handle_token"), token},
                            {QStringLiteral("types"), sourceType},
                            {QStringLiteral("multiple"), false},
                            {QStringLiteral("cursor_mode"), PortalCursorEmbedded}};
        request(QString::fromLatin1(ScreenCastInterface), QStringLiteral("SelectSources"),
                {QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), options},
                Stage::SelectingSources);
        return;
    }
    if (m_stage == Stage::SelectingSources) {
        const QString token = nextToken(QStringLiteral("start"));
        QVariantMap options{{QStringLiteral("handle_token"), token}};
        request(QString::fromLatin1(RemoteDesktopInterface), QStringLiteral("Start"),
                {QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), QString(), options},
                Stage::Starting);
        return;
    }
    if (m_stage != Stage::Starting)
        return;

    m_grantedDevices = results.value(QStringLiteral("devices")).toUInt();
    if ((m_grantedDevices & (PortalDeviceKeyboard | PortalDevicePointer)) == 0) {
        fail(QStringLiteral("Wayland 门户未授予键盘或鼠标控制权限。"));
        return;
    }
    if (!parseFirstStream(results.value(QStringLiteral("streams")), &m_streamNodeId,
                          &m_streamSize)) {
        if (tryAutomaticVirtualFallback(
                QStringLiteral("Wayland 门户没有返回可采集的物理显示器。"))) {
            return;
        }
        fail(QStringLiteral("Wayland 门户未返回可采集的显示器。"));
        return;
    }
    if (m_sourceMode == SourceMode::VirtualMonitor && m_streamSize.isEmpty())
        m_streamSize = m_requestedVirtualSize;
    const QString restoreToken = results.value(QStringLiteral("restore_token")).toString();
    if (!restoreToken.isEmpty()) {
        m_restoreToken = restoreToken;
        const QString restoreKey = m_sourceMode == SourceMode::VirtualMonitor
                                       ? QStringLiteral("agent/waylandVirtualRestoreToken")
                                       : QStringLiteral("agent/waylandPortalRestoreToken");
        QSettings().setValue(restoreKey, restoreToken);
    }
    QString error;
    if (!openPipeWire(m_streamNodeId, &error)) {
        fail(std::move(error));
        return;
    }
#if defined(REMOTE_HAS_LIBEI)
    if (!openEis(&error)) {
        fail(std::move(error));
        return;
    }
    m_useEis = true;
#endif
    m_stage = Stage::Active;
    if (m_sourceMode == SourceMode::VirtualMonitor) {
        m_status = m_useEis ? QStringLiteral("Wayland 虚拟显示器与低延迟 EIS 输入已启用")
                            : QStringLiteral("Wayland 虚拟显示器与兼容输入已启用");
    } else {
        m_status = m_useEis ? QStringLiteral("Wayland 屏幕与低延迟 EIS 输入已启用")
                            : QStringLiteral("Wayland 屏幕与兼容输入已启用");
    }
    emit diagnostic(m_status);
    emit sourceStateChanged(true, m_sourceMode == SourceMode::VirtualMonitor, {});
}

bool AgentWaylandPortal::openPipeWire(const uint nodeId, QString *error) {
    QDBusMessage message = QDBusMessage::createMethodCall(
        QString::fromLatin1(PortalService), QString::fromLatin1(PortalPath),
        QString::fromLatin1(ScreenCastInterface), QStringLiteral("OpenPipeWireRemote"));
    message.setArguments({QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), QVariantMap{}});
    const QDBusMessage reply = QDBusConnection::sessionBus().call(message, QDBus::Block, 3000);
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty()) {
        if (error)
            *error = QStringLiteral("无法打开 Wayland PipeWire 通道：%1").arg(reply.errorMessage());
        return false;
    }
    const auto descriptor = qvariant_cast<QDBusUnixFileDescriptor>(reply.arguments().constFirst());
    const int fd = descriptor.isValid() ? ::dup(descriptor.fileDescriptor()) : -1;
    if (fd < 0) {
        if (error) *error = QStringLiteral("Wayland 门户返回了无效的 PipeWire 文件描述符。");
        return false;
    }
    const QSize preferredSize = m_sourceMode == SourceMode::VirtualMonitor
                                    ? m_requestedVirtualSize : QSize{};
    return m_pipeWire->start(fd, nodeId, preferredSize, m_requestedMaxFps, error);
}

void AgentWaylandPortal::updateNegotiatedStreamSize(const QSize size) {
    if (!size.isValid() || m_streamSize == size)
        return;
    m_streamSize = size;
    if (m_stage == Stage::Active)
        emit sourceStateChanged(true, m_sourceMode == SourceMode::VirtualMonitor, {});
}

void AgentWaylandPortal::handlePipeWireFailure(QString error) {
    if (tryAutomaticVirtualFallback(error))
        return;
    fail(std::move(error));
}

bool AgentWaylandPortal::tryAutomaticVirtualFallback(const QString &reason) {
    const uint sourceTypes = availableSourceTypes();
    if (!AgentWaylandHeadlessPolicy::canFallbackToVirtual(
            m_automaticVirtualFallback, m_sourceMode == SourceMode::PhysicalMonitor,
            sourceTypes)) {
        return false;
    }

    const QSize fallbackSize = m_fallbackVirtualSize;
    const int fallbackFps = m_fallbackMaxFps;
    m_automaticVirtualFallback = false;
    const QString message = QStringLiteral("%1 正在自动切换到 %2×%3 的 Wayland 虚拟显示器。")
                                .arg(reason)
                                .arg(fallbackSize.width())
                                .arg(fallbackSize.height());
    m_status = message;
    emit diagnostic(message);
    QTimer::singleShot(0, this, [this, fallbackSize, fallbackFps] {
        QString error;
        if (startInternal(SourceMode::VirtualMonitor, fallbackSize, fallbackFps, false,
                          fallbackSize, &error)) {
            return;
        }
        fail(error.isEmpty() ? QStringLiteral("Wayland 虚拟显示器启动失败。")
                             : std::move(error));
    });
    return true;
}

bool AgentWaylandPortal::openEis(QString *error) {
    QDBusMessage message = QDBusMessage::createMethodCall(
        QString::fromLatin1(PortalService), QString::fromLatin1(PortalPath),
        QString::fromLatin1(RemoteDesktopInterface), QStringLiteral("ConnectToEIS"));
    message.setArguments({QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), QVariantMap{}});
    const QDBusMessage reply = QDBusConnection::sessionBus().call(message, QDBus::Block, 3000);
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty()) {
        if (error)
            *error = QStringLiteral("无法打开 Wayland EIS 输入通道：%1")
                         .arg(reply.errorMessage());
        return false;
    }
    const auto descriptor = qvariant_cast<QDBusUnixFileDescriptor>(reply.arguments().constFirst());
    const int fd = descriptor.isValid() ? ::dup(descriptor.fileDescriptor()) : -1;
    if (fd < 0) {
        if (error) *error = QStringLiteral("Wayland 门户返回了无效的 EIS 文件描述符。");
        return false;
    }
    return m_eis && m_eis->start(fd, error);
}

void AgentWaylandPortal::fail(QString error) {
    m_stage = Stage::Failed;
    m_status = std::move(error);
    if (m_pipeWire)
        m_pipeWire->stop();
    if (m_eis)
        m_eis->stop();
    m_useEis = false;
    closePortalSession();
    emit diagnostic(m_status);
    emit sourceStateChanged(false, m_sourceMode == SourceMode::VirtualMonitor, m_status);
}

void AgentWaylandPortal::closePortalSession() {
    if (m_sessionHandle.isEmpty())
        return;
    const QString sessionHandle = std::exchange(m_sessionHandle, {});
    QDBusMessage close = QDBusMessage::createMethodCall(
        QString::fromLatin1(PortalService), sessionHandle, QString::fromLatin1(SessionInterface),
        QStringLiteral("Close"));
    QDBusConnection::sessionBus().asyncCall(close);
}

bool AgentWaylandPortal::inject(const AgentInputMessage &message, QString *error) {
    if (!active()) {
        if (error)
            *error = m_status.isEmpty() ? QStringLiteral("Wayland 门户尚未准备好。") : m_status;
        return false;
    }
    // libei versions before the text capability can still carry pointer and
    // physical-key events efficiently. Committed IME text has no evdev
    // keycode, so keep it on the same authorized Portal session and inject
    // XKB-compatible Unicode keysyms instead of rejecting it or falling back
    // to X11. D-Bus preserves call order on this connection.
    if (message.type == AgentInputType::Text) {
        const auto keysyms = agentWaylandTextKeysyms(message.text.utf8);
        if (!keysyms) {
            if (error)
                *error = QStringLiteral("输入法提交的文本无效、包含不可注入的控制字符，或超过单次长度限制。");
            return false;
        }
        for (const uint keysym : *keysyms) {
            for (const uint state : {1U, 0U}) {
                QDBusMessage call = QDBusMessage::createMethodCall(
                    QString::fromLatin1(PortalService), QString::fromLatin1(PortalPath),
                    QString::fromLatin1(RemoteDesktopInterface),
                    QStringLiteral("NotifyKeyboardKeysym"));
                call.setArguments({QVariant::fromValue(QDBusObjectPath(m_sessionHandle)),
                                   QVariantMap{}, static_cast<int>(keysym), state});
                QDBusConnection::sessionBus().asyncCall(call);
            }
        }
        return true;
    }
    if (m_useEis)
        return m_eis && m_eis->inject(message, m_streamNodeId, error);
    QString method;
    QVariantList arguments{QVariant::fromValue(QDBusObjectPath(m_sessionHandle)), QVariantMap{}};
    switch (message.type) {
    case AgentInputType::PointerMove: {
        QSize coordinateSize = m_streamSize;
        if (coordinateSize.isEmpty()) {
            const QImage frame = latestFrame();
            coordinateSize = frame.size();
        }
        if (coordinateSize.isEmpty()) {
            if (error) *error = QStringLiteral("Wayland 屏幕流尚未产生首帧。");
            return false;
        }
        method = QStringLiteral("NotifyPointerMotionAbsolute");
        arguments << m_streamNodeId
                  << (static_cast<double>(message.pointerMove.x) *
                      std::max(0, coordinateSize.width() - 1) / 65535.0)
                  << (static_cast<double>(message.pointerMove.y) *
                      std::max(0, coordinateSize.height() - 1) / 65535.0);
        break;
    }
    case AgentInputType::PointerButton: {
        const uint button = agentLinuxButtonCode(message.pointerButton.button);
        if (button == 0) {
            if (error) *error = QStringLiteral("Wayland 不支持该鼠标按键。");
            return false;
        }
        // Keep the absolute cursor position coherent before the button event.
        AgentInputMessage move;
        move.type = AgentInputType::PointerMove;
        move.pointerMove = {message.pointerButton.x, message.pointerButton.y};
        if (!inject(move, error))
            return false;
        method = QStringLiteral("NotifyPointerButton");
        arguments << static_cast<int>(button)
                  << static_cast<uint>(message.pointerButton.action == AgentButtonAction::Press);
        break;
    }
    case AgentInputType::Wheel: {
        AgentInputMessage move;
        move.type = AgentInputType::PointerMove;
        move.pointerMove = {message.wheel.x, message.wheel.y};
        if (!inject(move, error))
            return false;
        method = QStringLiteral("NotifyPointerAxisDiscrete");
        const bool vertical = message.wheel.vertical != 0;
        arguments << static_cast<uint>(vertical ? 0 : 1)
                  << static_cast<int>(-(vertical ? message.wheel.vertical
                                                 : message.wheel.horizontal));
        break;
    }
    case AgentInputType::Key: {
        const uint key = agentLinuxKeyCode(message.key.usage);
        if (key == 0) {
            if (error) *error = QStringLiteral("该 USB HID 按键没有 Linux 映射。");
            return false;
        }
        method = QStringLiteral("NotifyKeyboardKeycode");
        arguments << static_cast<int>(key)
                  << static_cast<uint>(message.key.action != AgentKeyAction::Release);
        break;
    }
    case AgentInputType::ReleaseAll:
        return true;
    case AgentInputType::Text:
        Q_UNREACHABLE();
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QString::fromLatin1(PortalService), QString::fromLatin1(PortalPath),
        QString::fromLatin1(RemoteDesktopInterface), method);
    call.setArguments(arguments);
    QDBusConnection::sessionBus().asyncCall(call);
    return true;
}

std::shared_ptr<const AgentScreenCapture> createAgentWaylandPortalCapture() {
    return std::make_shared<AgentScreenCapture>(std::make_shared<WaylandPortalCaptureSource>());
}

} // namespace remote::agent
