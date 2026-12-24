#include "agent/AgentWaylandEisInput.h"

#include "agent/AgentLinuxInputCodes.h"
#include "agent/AgentWaylandPortal.h"

#include <QByteArray>
#include <QMetaObject>
#include <QSocketNotifier>
#include <QVector>

#if defined(REMOTE_HAS_LIBEI)
#include <libei.h>
#endif

#include <algorithm>
#include <utility>

#include <unistd.h>

namespace remote::agent {

struct AgentWaylandEisInput::Impl {
    explicit Impl(AgentWaylandPortal *portal) : owner(portal) {}

    bool start(int fd, QString *error) {
#if defined(REMOTE_HAS_LIBEI)
        stop();
        context = ei_new_sender(this);
        if (!context) {
            ::close(fd);
            if (error)
                *error = QStringLiteral("无法创建 Wayland EIS 输入上下文。");
            return false;
        }
        ei_configure_name(context, "PlaDesk controlled desktop");
        if (ei_setup_backend_fd(context, fd) < 0) {
            context = ei_unref(context);
            if (error)
                *error = QStringLiteral("无法连接 Wayland EIS 输入通道。");
            return false;
        }
        notifier = new QSocketNotifier(ei_get_fd(context), QSocketNotifier::Read, owner);
        QObject::connect(notifier, &QSocketNotifier::activated, owner,
                         [this](QSocketDescriptor, QSocketNotifier::Type) { dispatch(); });
        return true;
#else
        ::close(fd);
        if (error)
            *error = QStringLiteral("此版本未编译 Wayland libei 输入支持。");
        return false;
#endif
    }

    void stop() {
#if defined(REMOTE_HAS_LIBEI)
        delete notifier;
        notifier = nullptr;
        for (Device &entry : devices) {
            if (connected && entry.resumed)
                ei_device_stop_emulating(entry.handle);
            entry.handle = ei_device_unref(entry.handle);
        }
        devices.clear();
        if (context)
            context = ei_unref(context);
        connected = false;
#endif
    }

    bool inject(const AgentInputMessage &message, const uint streamNodeId, QString *error) {
#if defined(REMOTE_HAS_LIBEI)
        if (!context || !connected) {
            if (error)
                *error = QStringLiteral("Wayland EIS 输入通道尚未准备好。");
            return false;
        }
        switch (message.type) {
        case AgentInputType::PointerMove:
            return move(message.pointerMove.x, message.pointerMove.y, streamNodeId, error);
        case AgentInputType::PointerButton: {
            if (!move(message.pointerButton.x, message.pointerButton.y, streamNodeId, error))
                return false;
            ei_device *device = deviceFor(EI_DEVICE_CAP_BUTTON);
            const uint button = agentLinuxButtonCode(message.pointerButton.button);
            if (!device || button == 0) {
                if (error)
                    *error = QStringLiteral("Wayland EIS 没有可用的鼠标按键设备。");
                return false;
            }
            ei_device_button_button(device, button,
                                    message.pointerButton.action == AgentButtonAction::Press);
            ei_device_frame(device, ei_now(context));
            return true;
        }
        case AgentInputType::Wheel: {
            if (!move(message.wheel.x, message.wheel.y, streamNodeId, error))
                return false;
            ei_device *device = deviceFor(EI_DEVICE_CAP_SCROLL);
            if (!device) {
                if (error)
                    *error = QStringLiteral("Wayland EIS 没有可用的滚轮设备。");
                return false;
            }
            ei_device_scroll_discrete(device, -message.wheel.horizontal,
                                      -message.wheel.vertical);
            ei_device_frame(device, ei_now(context));
            return true;
        }
        case AgentInputType::Key: {
            ei_device *device = deviceFor(EI_DEVICE_CAP_KEYBOARD);
            const uint key = agentLinuxKeyCode(message.key.usage);
            if (!device || key == 0) {
                if (error)
                    *error = QStringLiteral("Wayland EIS 没有可用的键盘映射。");
                return false;
            }
            ei_device_keyboard_key(device, key,
                                   message.key.action != AgentKeyAction::Release);
            ei_device_frame(device, ei_now(context));
            return true;
        }
        case AgentInputType::ReleaseAll:
            return true;
        case AgentInputType::Text:
            if (error)
                *error = QStringLiteral("Wayland EIS 需要按键事件，不能直接注入文本。");
            return false;
        }
#else
        Q_UNUSED(message)
        Q_UNUSED(streamNodeId)
        if (error)
            *error = QStringLiteral("此版本未编译 Wayland libei 输入支持。");
#endif
        return false;
    }

#if defined(REMOTE_HAS_LIBEI)
    struct Device {
        ei_device *handle = nullptr;
        bool resumed = false;
    };

    void dispatch() {
        if (!context)
            return;
        ei_dispatch(context);
        while (ei_event *event = ei_get_event(context)) {
            const ei_event_type type = ei_event_get_type(event);
            ei_device *eventDevice = ei_event_get_device(event);
            switch (type) {
            case EI_EVENT_CONNECT:
                connected = true;
                break;
            case EI_EVENT_DISCONNECT:
                connected = false;
                QMetaObject::invokeMethod(owner, [portal = owner] {
                    emit portal->diagnostic(QStringLiteral("Wayland EIS 输入通道已断开。"));
                });
                break;
            case EI_EVENT_SEAT_ADDED:
                ei_seat_bind_capabilities(ei_event_get_seat(event),
                                          EI_DEVICE_CAP_POINTER_ABSOLUTE,
                                          EI_DEVICE_CAP_POINTER, EI_DEVICE_CAP_BUTTON,
                                          EI_DEVICE_CAP_SCROLL, EI_DEVICE_CAP_KEYBOARD, nullptr);
                break;
            case EI_EVENT_DEVICE_ADDED:
                if (eventDevice)
                    devices.append({ei_device_ref(eventDevice), false});
                break;
            case EI_EVENT_DEVICE_RESUMED:
                if (Device *entry = find(eventDevice)) {
                    entry->resumed = true;
                    ei_device_start_emulating(entry->handle, ++sequence);
                }
                break;
            case EI_EVENT_DEVICE_PAUSED:
                if (Device *entry = find(eventDevice))
                    entry->resumed = false;
                break;
            case EI_EVENT_DEVICE_REMOVED:
                remove(eventDevice);
                break;
            default:
                break;
            }
            ei_event_unref(event);
        }
    }

    Device *find(ei_device *handle) {
        const auto it = std::find_if(devices.begin(), devices.end(),
                                     [handle](const Device &entry) {
                                         return entry.handle == handle;
                                     });
        return it == devices.end() ? nullptr : &*it;
    }

    void remove(ei_device *handle) {
        const auto it = std::find_if(devices.begin(), devices.end(),
                                     [handle](const Device &entry) {
                                         return entry.handle == handle;
                                     });
        if (it == devices.end())
            return;
        it->handle = ei_device_unref(it->handle);
        devices.erase(it);
    }

    ei_device *deviceFor(const ei_device_capability capability) {
        for (const Device &entry : std::as_const(devices)) {
            if (entry.resumed && ei_device_has_capability(entry.handle, capability))
                return entry.handle;
        }
        return nullptr;
    }

    bool move(const std::uint16_t normalizedX, const std::uint16_t normalizedY,
              const uint streamNodeId, QString *error) {
        ei_device *fallbackDevice = nullptr;
        ei_region *fallbackRegion = nullptr;
        ei_device *selectedDevice = nullptr;
        ei_region *selectedRegion = nullptr;
        const QByteArray mappingId = QByteArray::number(streamNodeId);
        for (const Device &entry : std::as_const(devices)) {
            if (!entry.resumed ||
                !ei_device_has_capability(entry.handle, EI_DEVICE_CAP_POINTER_ABSOLUTE))
                continue;
            for (std::size_t index = 0;; ++index) {
                ei_region *region = ei_device_get_region(entry.handle, index);
                if (!region)
                    break;
                if (!fallbackRegion) {
                    fallbackDevice = entry.handle;
                    fallbackRegion = region;
                }
                const char *id = ei_region_get_mapping_id(region);
                if (id && mappingId == id) {
                    selectedDevice = entry.handle;
                    selectedRegion = region;
                    break;
                }
            }
            if (selectedRegion)
                break;
        }
        if (!selectedRegion) {
            selectedDevice = fallbackDevice;
            selectedRegion = fallbackRegion;
        }
        if (!selectedDevice || !selectedRegion) {
            if (error)
                *error = QStringLiteral("Wayland EIS 没有可用的绝对坐标区域。");
            return false;
        }
        const uint32_t width = ei_region_get_width(selectedRegion);
        const uint32_t height = ei_region_get_height(selectedRegion);
        if (width == 0 || height == 0) {
            if (error)
                *error = QStringLiteral("Wayland EIS 返回了空的绝对坐标区域。");
            return false;
        }
        const double x = static_cast<double>(ei_region_get_x(selectedRegion)) +
                         static_cast<double>(normalizedX) / 65535.0 *
                             static_cast<double>(width - 1U);
        const double y = static_cast<double>(ei_region_get_y(selectedRegion)) +
                         static_cast<double>(normalizedY) / 65535.0 *
                             static_cast<double>(height - 1U);
        ei_device_pointer_motion_absolute(selectedDevice, x, y);
        ei_device_frame(selectedDevice, ei_now(context));
        return true;
    }

    ei *context = nullptr;
    QSocketNotifier *notifier = nullptr;
    QVector<Device> devices;
    std::uint32_t sequence = 0;
    bool connected = false;
#endif
    AgentWaylandPortal *owner = nullptr;
};

AgentWaylandEisInput::AgentWaylandEisInput(AgentWaylandPortal *owner)
    : m_impl(std::make_unique<Impl>(owner)) {}

AgentWaylandEisInput::~AgentWaylandEisInput() { stop(); }

bool AgentWaylandEisInput::start(const int fd, QString *error) {
    return m_impl->start(fd, error);
}

void AgentWaylandEisInput::stop() {
    if (m_impl)
        m_impl->stop();
}

bool AgentWaylandEisInput::inject(const AgentInputMessage &message, const uint streamNodeId,
                                  QString *error) {
    return m_impl && m_impl->inject(message, streamNodeId, error);
}

} // namespace remote::agent
