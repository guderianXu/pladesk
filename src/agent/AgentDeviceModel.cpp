#include "agent/AgentDeviceModel.h"

#include <QJsonArray>
#include <QLocale>

#include <algorithm>

namespace remote::agent {
namespace {

constexpr qsizetype DeviceIdLength = 32;
constexpr qsizetype MaximumDisplayNameLength = 128;
constexpr qsizetype MaximumPlatformLength = 32;

bool lowerHex(const QStringView value, const qsizetype length) {
    if (value.size() != length)
        return false;
    return std::all_of(value.cbegin(), value.cend(), [](const QChar character) {
        return character.isDigit() ||
               (character >= QLatin1Char('a') && character <= QLatin1Char('f'));
    });
}

bool boundedText(const QString &value, const qsizetype maximum) {
    return !value.isEmpty() && value == value.trimmed() && value.size() <= maximum &&
           !value.contains(QChar::Null) && !value.contains(QLatin1Char('\n')) &&
           !value.contains(QLatin1Char('\r'));
}

bool parseLastSeen(const QJsonValue &value, QDateTime *date) {
    if (value.isDouble()) {
        const double epoch = value.toDouble();
        if (epoch < 0 || epoch > 4102444800.0 || std::floor(epoch) != epoch)
            return false;
        *date = QDateTime::fromSecsSinceEpoch(static_cast<qint64>(epoch), Qt::UTC);
        return true;
    }
    if (!value.isString())
        return false;
    const QDateTime parsed = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    if (!parsed.isValid())
        return false;
    *date = parsed.toUTC();
    return true;
}

} // namespace

AgentDeviceModel::AgentDeviceModel(QObject *parent) : QAbstractListModel(parent) {}

int AgentDeviceModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_devices.size();
}

QVariant AgentDeviceModel::data(const QModelIndex &index, const int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_devices.size())
        return {};
    const AgentDevice &device = m_devices.at(index.row());
    const bool local = device.id == m_localDeviceId;
    const Status status = statusFor(device, local);
    switch (role) {
    case IdRole: return device.id;
    case DisplayNameRole: return device.displayName;
    case PlatformRole: return device.platform;
    case OnlineRole: return device.online;
    case BusyRole: return device.busy;
    case LocalDeviceRole: return local;
    case StatusRole: return static_cast<int>(status);
    case StatusLabelRole: return statusLabelFor(status);
    case LastSeenEpochRole: return device.lastSeenAt.toSecsSinceEpoch();
    case LastSeenLabelRole: return lastSeenLabelFor(device);
    case ScreenCaptureRole: return device.screenCapture;
    case NativeGamepadRole: return device.nativeGamepad;
    case CanConnectRole: return device.online && !device.busy && !local && device.screenCapture;
    case DiagnosticReasonRole: return diagnosticFor(device, local);
    default: return {};
    }
}

QHash<int, QByteArray> AgentDeviceModel::roleNames() const {
    return {{IdRole, "id"}, {DisplayNameRole, "displayName"}, {PlatformRole, "platform"},
            {OnlineRole, "online"}, {BusyRole, "busy"}, {LocalDeviceRole, "isLocalDevice"},
            {StatusRole, "status"}, {StatusLabelRole, "statusLabel"},
            {LastSeenEpochRole, "lastSeenEpoch"}, {LastSeenLabelRole, "lastSeenLabel"},
            {ScreenCaptureRole, "screenCapture"}, {NativeGamepadRole, "nativeGamepad"},
            {CanConnectRole, "canConnect"},
            {DiagnosticReasonRole, "diagnosticReason"}};
}

int AgentDeviceModel::count() const noexcept { return m_devices.size(); }
int AgentDeviceModel::remoteCount() const noexcept {
    return static_cast<int>(std::count_if(m_devices.cbegin(), m_devices.cend(), [this](const AgentDevice &device) {
        return device.id != m_localDeviceId;
    }));
}
bool AgentDeviceModel::loading() const noexcept { return m_loading; }
bool AgentDeviceModel::stale() const noexcept { return m_stale; }
bool AgentDeviceModel::empty() const noexcept { return m_devices.isEmpty(); }
QString AgentDeviceModel::localDeviceId() const { return m_localDeviceId; }

void AgentDeviceModel::setLocalDeviceId(QString id) {
    if (!id.isEmpty() && !lowerHex(id, DeviceIdLength))
        id.clear();
    if (m_localDeviceId == id)
        return;
    const int previousRemoteCount = remoteCount();
    m_localDeviceId = std::move(id);
    if (!m_devices.isEmpty())
        emit dataChanged(index(0), index(m_devices.size() - 1),
                         {LocalDeviceRole, StatusRole, StatusLabelRole, CanConnectRole,
                          DiagnosticReasonRole});
    if (previousRemoteCount != remoteCount())
        emit remoteCountChanged();
}

void AgentDeviceModel::setLoading(const bool loading) {
    if (m_loading == loading)
        return;
    m_loading = loading;
    emit loadingChanged();
}

void AgentDeviceModel::setStale(const bool stale) {
    if (m_stale == stale)
        return;
    m_stale = stale;
    emit staleChanged();
}

bool AgentDeviceModel::replaceFromServerJson(const QJsonObject &body, QString *error) {
    QList<AgentDevice> parsed;
    if (!parseDevices(body, &parsed, error))
        return false;
    const bool changedCount = parsed.size() != m_devices.size();
    const int previousRemoteCount = remoteCount();
    beginResetModel();
    m_devices = std::move(parsed);
    endResetModel();
    setStale(false);
    if (changedCount)
        emit countChanged();
    if (previousRemoteCount != remoteCount())
        emit remoteCountChanged();
    return true;
}

void AgentDeviceModel::clear() {
    if (m_devices.isEmpty())
        return;
    const int previousRemoteCount = remoteCount();
    beginResetModel();
    m_devices.clear();
    endResetModel();
    emit countChanged();
    if (previousRemoteCount != 0)
        emit remoteCountChanged();
}

bool AgentDeviceModel::parseDevices(const QJsonObject &body, QList<AgentDevice> *devices,
                                     QString *error) {
    const QJsonValue value = body.value(QStringLiteral("devices"));
    if (!value.isArray()) {
        if (error) *error = QStringLiteral("账户服务器没有返回设备列表。");
        return false;
    }
    const QJsonArray array = value.toArray();
    if (array.size() > 10'000) {
        if (error) *error = QStringLiteral("账户服务器返回的设备数量过多。");
        return false;
    }
    QList<AgentDevice> parsed;
    parsed.reserve(array.size());
    QSet<QString> ids;
    for (const QJsonValue &value : array) {
        if (!value.isObject()) {
            if (error) *error = QStringLiteral("账户服务器返回了无效设备。");
            return false;
        }
        const QJsonObject object = value.toObject();
        AgentDevice device;
        device.id = object.value(QStringLiteral("id")).toString();
        device.displayName = object.value(QStringLiteral("displayName")).toString();
        device.platform = object.value(QStringLiteral("platform")).toString();
        device.protocolVersion = object.value(QStringLiteral("protocolVersion")).toInt(-1);
        device.publicKey = object.value(QStringLiteral("publicKey")).toString();
        const QJsonValue online = object.value(QStringLiteral("online"));
        const QJsonValue busy = object.value(QStringLiteral("busy"));
        if (!lowerHex(device.id, DeviceIdLength) || !boundedText(device.displayName, MaximumDisplayNameLength) ||
            !boundedText(device.platform, MaximumPlatformLength) || device.protocolVersion < 1 ||
            device.protocolVersion > 1'000 || device.publicKey.size() < 40 ||
            device.publicKey.size() > 128 || !online.isBool() || (!busy.isUndefined() && !busy.isBool()) ||
            !object.value(QStringLiteral("capabilities")).isObject() ||
            !parseLastSeen(object.value(QStringLiteral("lastSeenAt")), &device.lastSeenAt) ||
            ids.contains(device.id)) {
            if (error) *error = QStringLiteral("账户服务器返回的设备数据格式无效。");
            return false;
        }
        const QByteArray key = QByteArray::fromBase64(device.publicKey.toLatin1());
        if (key.size() != 32) {
            if (error) *error = QStringLiteral("账户服务器返回了无效的设备公钥。");
            return false;
        }
        const QJsonObject capabilities = object.value(QStringLiteral("capabilities")).toObject();
        const QJsonValue capture = capabilities.value(QStringLiteral("screenCapture"));
        const QJsonValue gamepad = capabilities.value(QStringLiteral("nativeGamepad"));
        if ((!capture.isUndefined() && !capture.isBool()) ||
            (!gamepad.isUndefined() && !gamepad.isBool())) {
            if (error) *error = QStringLiteral("账户服务器返回了无效的设备能力信息。");
            return false;
        }
        ids.insert(device.id);
        device.online = online.toBool();
        device.busy = busy.toBool(false);
        device.screenCapture = capture.toBool(false);
        device.nativeGamepad = gamepad.toBool(false);
        parsed.append(std::move(device));
    }
    *devices = std::move(parsed);
    return true;
}

AgentDeviceModel::Status AgentDeviceModel::statusFor(const AgentDevice &device, const bool local) noexcept {
    if (local) return ThisDevice;
    if (device.busy) return Busy;
    return device.online ? Online : Offline;
}

QString AgentDeviceModel::statusLabelFor(const Status status) {
    switch (status) {
    case Online: return QStringLiteral("在线");
    case Busy: return QStringLiteral("使用中");
    case ThisDevice: return QStringLiteral("当前电脑");
    case Removed: return QStringLiteral("已移除");
    case Error: return QStringLiteral("异常");
    case Offline: return QStringLiteral("离线");
    }
    return QStringLiteral("离线");
}

QString AgentDeviceModel::lastSeenLabelFor(const AgentDevice &device) {
    if (!device.lastSeenAt.isValid() || device.lastSeenAt.toSecsSinceEpoch() <= 0)
        return QStringLiteral("从未上线");
    return QLocale().toString(device.lastSeenAt.toLocalTime(), QLocale::ShortFormat);
}

QString AgentDeviceModel::diagnosticFor(const AgentDevice &device, const bool local) {
    if (local) return QStringLiteral("当前电脑已添加到账户");
    if (!device.screenCapture) return QStringLiteral("这台电脑暂不支持屏幕捕获");
    if (device.busy) return QStringLiteral("这台电脑正在被使用");
    if (!device.online) return QStringLiteral("这台电脑当前离线，请确认 PlaDesk 正在运行");
    return {};
}

} // namespace remote::agent
