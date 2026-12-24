#include "platform/WaylandVulkanDevice.h"

#include <QGuiApplication>

#if defined(REMOTE_HAS_WAYLAND_DMABUF_FEEDBACK) && QT_CONFIG(vulkan)
#include "linux-dmabuf-client-protocol.h"
#include <QFile>
#include <QFileInfo>
#include <QVulkanFunctions>
#include <QVulkanInstance>
#include <QElapsedTimer>
#include <QDebug>
#include <wayland-client.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <poll.h>
#include <cerrno>
#include <cstring>
#include <optional>
#include <vector>

namespace {
struct Feedback {
    zwp_linux_dmabuf_v1 *manager = nullptr;
    zwp_linux_dmabuf_feedback_v1 *feedback = nullptr;
    std::optional<dev_t> device;
    bool done = false;
};

const zwp_linux_dmabuf_feedback_v1_listener feedbackListener = {
    [](void *data, zwp_linux_dmabuf_feedback_v1 *) { static_cast<Feedback *>(data)->done = true; },
    [](void *, zwp_linux_dmabuf_feedback_v1 *, int32_t fd, uint32_t) { close(fd); },
    [](void *data, zwp_linux_dmabuf_feedback_v1 *, wl_array *array) {
        if (array->size == sizeof(dev_t)) {
            dev_t device;
            std::memcpy(&device, array->data, sizeof(device));
            static_cast<Feedback *>(data)->device = device;
        }
    },
    [](void *, zwp_linux_dmabuf_feedback_v1 *) {},
    [](void *, zwp_linux_dmabuf_feedback_v1 *, wl_array *) {},
    [](void *, zwp_linux_dmabuf_feedback_v1 *, wl_array *) {},
    [](void *, zwp_linux_dmabuf_feedback_v1 *, uint32_t) {}
};

std::optional<dev_t> compositorDevice() {
    // A short-lived independent connection cannot consume Qt's own events or
    // interfere with a surface's callback queue. No window/buffer is created.
    wl_display *display = wl_display_connect(nullptr);
    if (!display)
        return std::nullopt;
    Feedback state;
    wl_registry *registry = wl_display_get_registry(display);
    const wl_registry_listener registryListener = {
        [](void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
            auto &state = *static_cast<Feedback *>(data);
            if (state.manager || version < 4 || std::strcmp(interface, "zwp_linux_dmabuf_v1") != 0)
                return;
            state.manager = static_cast<zwp_linux_dmabuf_v1 *>(
                wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, 4));
            state.feedback = zwp_linux_dmabuf_v1_get_default_feedback(state.manager);
            zwp_linux_dmabuf_feedback_v1_add_listener(state.feedback, &feedbackListener, &state);
        },
        [](void *, wl_registry *, uint32_t) {}
    };
    wl_registry_add_listener(registry, &registryListener, &state);
    wl_callback *sync = wl_display_sync(display);
    const wl_callback_listener syncListener = {
        [](void *data, wl_callback *, uint32_t) {
            auto &state = *static_cast<Feedback *>(data);
            if (!state.manager)
                state.done = true;
        }
    };
    wl_callback_add_listener(sync, &syncListener, &state);
    QElapsedTimer deadline;
    deadline.start();
    while (!state.done && deadline.elapsed() < 1000) {
        if (wl_display_dispatch_pending(display) < 0 || state.done)
            break;
        if (wl_display_prepare_read(display) != 0)
            continue;
        const int flushed = wl_display_flush(display);
        if (flushed < 0 && errno != EAGAIN) {
            wl_display_cancel_read(display);
            break;
        }
        pollfd descriptor{wl_display_get_fd(display), short(POLLIN | (flushed < 0 ? POLLOUT : 0)), 0};
        const int remaining = qMax(0, 1000 - int(deadline.elapsed()));
        const int ready = poll(&descriptor, 1, remaining);
        if (ready > 0 && (descriptor.revents & POLLIN)) {
            if (wl_display_read_events(display) < 0)
                break;
        } else {
            wl_display_cancel_read(display);
            if (ready < 0 && errno == EINTR)
                continue;
            if (ready <= 0 || (descriptor.revents & (POLLERR | POLLHUP)))
                break;
        }
    }
    if (state.feedback)
        zwp_linux_dmabuf_feedback_v1_destroy(state.feedback);
    if (state.manager)
        zwp_linux_dmabuf_v1_destroy(state.manager);
    wl_callback_destroy(sync);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return state.done ? state.device : std::nullopt;
}
}
#endif

namespace remote::platform {
bool selectCompositorOpenGlVendor() {
#if defined(REMOTE_HAS_WAYLAND_DMABUF_FEEDBACK) && QT_CONFIG(vulkan)
    if (!QGuiApplication::platformName().startsWith(QStringLiteral("wayland")) ||
        qEnvironmentVariableIsSet("__EGL_VENDOR_LIBRARY_FILENAMES"))
        return false;
    const auto device = compositorDevice();
    if (!device)
        return false;
    const QString vendorPath = QStringLiteral("/sys/dev/char/%1:%2/device/vendor")
                                   .arg(major(*device)).arg(minor(*device));
    QFile vendorFile(vendorPath);
    if (!vendorFile.open(QIODevice::ReadOnly) || vendorFile.readAll().trimmed() != "0x10de")
        return false;
    const QByteArray nvidiaVendor = "/usr/share/glvnd/egl_vendor.d/10_nvidia.json";
    if (!QFileInfo::exists(QString::fromUtf8(nvidiaVendor)))
        return false;
    if (!qputenv("__EGL_VENDOR_LIBRARY_FILENAMES", nvidiaVendor))
        return false;
    qInfo("Wayland compositor uses NVIDIA; selecting its EGL vendor for GPU OpenGL presentation");
    return true;
#else
    return false;
#endif
}

bool selectCompositorVulkanDevice() {
#if defined(REMOTE_HAS_WAYLAND_DMABUF_FEEDBACK) && QT_CONFIG(vulkan)
    if (!QGuiApplication::platformName().startsWith(QStringLiteral("wayland")) ||
        qEnvironmentVariableIsSet("QT_VK_PHYSICAL_DEVICE_INDEX"))
        return false;
    const QByteArray backend = qgetenv("QSG_RHI_BACKEND");
    if (!backend.isEmpty() && backend != "vulkan")
        return false;
    const auto device = compositorDevice();
    if (!device)
        return false;
    QVulkanInstance instance;
    instance.setApiVersion(QVersionNumber(1, 1));
    if (!instance.create())
        return false;
    auto *functions = instance.functions();
    const auto properties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
        instance.getInstanceProcAddr("vkGetPhysicalDeviceProperties2"));
    if (!functions || !properties2)
        return false;
    uint32_t count = 0;
    if (functions->vkEnumeratePhysicalDevices(instance.vkInstance(), &count, nullptr) != VK_SUCCESS)
        return false;
    std::vector<VkPhysicalDevice> devices(count);
    if (functions->vkEnumeratePhysicalDevices(instance.vkInstance(), &count, devices.data()) != VK_SUCCESS)
        return false;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t extensionCount = 0;
        if (functions->vkEnumerateDeviceExtensionProperties(devices[index], nullptr, &extensionCount, nullptr) != VK_SUCCESS)
            continue;
        std::vector<VkExtensionProperties> extensions(extensionCount);
        if (functions->vkEnumerateDeviceExtensionProperties(devices[index], nullptr, &extensionCount, extensions.data()) != VK_SUCCESS)
            continue;
        bool hasDrm = false;
        for (uint32_t extension = 0; extension < extensionCount; ++extension)
            hasDrm |= std::strcmp(extensions[extension].extensionName, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME) == 0;
        if (!hasDrm)
            continue;
        VkPhysicalDeviceDrmPropertiesEXT drm{};
        drm.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT;
        VkPhysicalDeviceProperties2 properties{};
        properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties.pNext = &drm;
        properties2(devices[index], &properties);
        const bool matches = (drm.hasPrimary && drm.primaryMajor == major(*device) && drm.primaryMinor == minor(*device)) ||
                             (drm.hasRender && drm.renderMajor == major(*device) && drm.renderMinor == minor(*device));
        if (!matches || properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
            continue;
        qputenv("QT_VK_PHYSICAL_DEVICE_INDEX", QByteArray::number(index));
        qInfo("Wayland compositor DRM device %u:%u; Vulkan presentation device %u: %s",
              major(*device), minor(*device), index, properties.properties.deviceName);
        return true;
    }
    qWarning("Could not match Wayland compositor DRM device to a hardware Vulkan device; retaining default selection");
#endif
    return false;
}
}
