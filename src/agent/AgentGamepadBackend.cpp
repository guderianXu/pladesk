#include "AgentGamepadBackend.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <xinput.h>
#ifdef REMOTE_HAS_VIGEM_GAMEPAD
#include <ViGEm/Client.h>
#endif
#endif

#ifdef Q_OS_LINUX
#include <cerrno>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace remote::agent {
namespace {

class UnsupportedSource final : public AgentGamepadSource {
  public:
    AgentGamepadBackendInfo info() const override {
        return {false, QStringLiteral("unsupported"),
                QStringLiteral("当前平台没有可用的原生手柄采集后端。")};
    }
    std::array<std::optional<AgentGamepadState>, 4> poll() override {
        return {};
    }
    void applyFeedback(const AgentGamepadFeedback &) override {}
};

class UnsupportedSink final : public AgentGamepadSink {
  public:
    AgentGamepadBackendInfo info() const override {
        return {false, QStringLiteral("unsupported"),
                QStringLiteral("当前平台没有可用的虚拟手柄后端。")};
    }
    bool apply(const AgentGamepadState &, QString *error) override {
        if (error)
            *error = info().error;
        return false;
    }
    void releaseAll() noexcept override {}
    std::vector<AgentGamepadFeedback> takeFeedback() override {
        return {};
    }
};

#ifdef Q_OS_WIN

class XInputSource final : public AgentGamepadSource {
  public:
    using GetState = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
    using SetState = DWORD(WINAPI *)(DWORD, XINPUT_VIBRATION *);

    XInputSource() {
        constexpr const wchar_t *libraries[] = {L"xinput1_4.dll", L"xinput9_1_0.dll",
                                                L"xinput1_3.dll"};
        for (const auto *library : libraries) {
            m_module = LoadLibraryW(library);
            if (m_module)
                break;
        }
        if (m_module) {
            const auto getState = GetProcAddress(m_module, "XInputGetState");
            const auto setState = GetProcAddress(m_module, "XInputSetState");
            static_assert(sizeof(getState) == sizeof(m_getState));
            static_assert(sizeof(setState) == sizeof(m_setState));
            std::memcpy(&m_getState, &getState, sizeof(m_getState));
            std::memcpy(&m_setState, &setState, sizeof(m_setState));
        }
    }

    ~XInputSource() override {
        for (std::uint8_t slot = 0; slot < 4; ++slot)
            applyFeedback({slot, 0, 0, 0});
        if (m_module)
            FreeLibrary(m_module);
    }

    AgentGamepadBackendInfo info() const override {
        return m_getState
                   ? AgentGamepadBackendInfo{true, QStringLiteral("XInput"), {}}
                   : AgentGamepadBackendInfo{false, QStringLiteral("XInput"),
                                             QStringLiteral("无法加载 Windows XInput 运行库。")};
    }

    std::array<std::optional<AgentGamepadState>, 4> poll() override {
        std::array<std::optional<AgentGamepadState>, 4> states;
        if (!m_getState)
            return states;
        for (DWORD slot = 0; slot < 4; ++slot) {
            XINPUT_STATE native{};
            AgentGamepadState state;
            state.slot = static_cast<std::uint8_t>(slot);
            state.connected = m_getState(slot, &native) == ERROR_SUCCESS;
            if (state.connected) {
                state.buttons = native.Gamepad.wButtons;
                state.leftTrigger = native.Gamepad.bLeftTrigger;
                state.rightTrigger = native.Gamepad.bRightTrigger;
                state.leftX = native.Gamepad.sThumbLX;
                state.leftY = native.Gamepad.sThumbLY;
                state.rightX = native.Gamepad.sThumbRX;
                state.rightY = native.Gamepad.sThumbRY;
            }
            states[slot] = state;
        }
        return states;
    }

    void applyFeedback(const AgentGamepadFeedback &feedback) override {
        if (!m_setState || feedback.slot >= 4)
            return;
        XINPUT_VIBRATION vibration{feedback.lowFrequencyMotor, feedback.highFrequencyMotor};
        static_cast<void>(m_setState(feedback.slot, &vibration));
    }

  private:
    HMODULE m_module = nullptr;
    GetState m_getState = nullptr;
    SetState m_setState = nullptr;
};

#ifdef REMOTE_HAS_VIGEM_GAMEPAD

class VigemSink final : public AgentGamepadSink {
  public:
    VigemSink() {
        for (std::uint8_t index = 0; index < m_slots.size(); ++index)
            m_slots[index].feedback = {this, index};
        m_client = vigem_alloc();
        if (!m_client) {
            m_info.error = QStringLiteral("无法初始化 Windows 虚拟手柄客户端。");
            return;
        }
        const VIGEM_ERROR result = vigem_connect(m_client);
        if (!VIGEM_SUCCESS(result)) {
            m_info.error = describeError(result);
            vigem_free(m_client);
            m_client = nullptr;
            return;
        }
        m_info.available = true;
        m_info.error.clear();
    }

    ~VigemSink() override {
        releaseAll();
        if (m_client) {
            vigem_disconnect(m_client);
            vigem_free(m_client);
        }
    }

    AgentGamepadBackendInfo info() const override {
        return m_info;
    }

    bool apply(const AgentGamepadState &state, QString *error) override {
        if (state.slot >= m_slots.size())
            return false;
        if (!state.connected) {
            remove(state.slot);
            return true;
        }
        if (!m_client) {
            if (error)
                *error = m_info.error;
            return false;
        }
        if (!m_slots[state.slot].target && !create(state.slot, error))
            return false;

        XUSB_REPORT report{};
        report.wButtons = static_cast<USHORT>(state.buttons & 0xffffU);
        report.bLeftTrigger = state.leftTrigger;
        report.bRightTrigger = state.rightTrigger;
        report.sThumbLX = state.leftX;
        report.sThumbLY = state.leftY;
        report.sThumbRX = state.rightX;
        report.sThumbRY = state.rightY;
        const VIGEM_ERROR result =
            vigem_target_x360_update(m_client, m_slots[state.slot].target, report);
        if (!VIGEM_SUCCESS(result)) {
            const QString message = describeError(result);
            remove(state.slot);
            if (error)
                *error = message;
            return false;
        }
        return true;
    }

    void releaseAll() noexcept override {
        for (std::uint8_t slot = 0; slot < m_slots.size(); ++slot)
            remove(slot);
        std::lock_guard lock(m_feedbackMutex);
        m_feedback.clear();
    }

    std::vector<AgentGamepadFeedback> takeFeedback() override {
        std::lock_guard lock(m_feedbackMutex);
        return std::exchange(m_feedback, {});
    }

  private:
    struct FeedbackContext {
        VigemSink *owner = nullptr;
        std::uint8_t slot = 0;
    };

    struct Slot {
        PVIGEM_TARGET target = nullptr;
        FeedbackContext feedback;
    };

    static QString describeError(const VIGEM_ERROR error) {
        switch (error) {
        case VIGEM_ERROR_BUS_NOT_FOUND:
            return QStringLiteral("未检测到 ViGEmBus 虚拟手柄驱动；请重新运行 PlaDesk 安装程序。");
        case VIGEM_ERROR_BUS_VERSION_MISMATCH:
            return QStringLiteral("ViGEmBus 与 PlaDesk 的虚拟手柄客户端版本不兼容。");
        case VIGEM_ERROR_NO_FREE_SLOT:
            return QStringLiteral("Windows 没有可用的虚拟手柄槽位。");
        case VIGEM_ERROR_BUS_ACCESS_FAILED:
            return QStringLiteral("Windows 拒绝访问 ViGEmBus 虚拟手柄驱动。");
        default:
            return QStringLiteral("Windows 虚拟手柄操作失败（0x%1）。")
                .arg(QString::number(static_cast<std::uint32_t>(error), 16).toUpper());
        }
    }

    bool create(const std::uint8_t index, QString *error) {
        PVIGEM_TARGET target = vigem_target_x360_alloc();
        if (!target) {
            if (error)
                *error = QStringLiteral("无法分配 Xbox 360 虚拟手柄。");
            return false;
        }
        VIGEM_ERROR result = vigem_target_add(m_client, target);
        if (!VIGEM_SUCCESS(result)) {
            if (error)
                *error = describeError(result);
            vigem_target_free(target);
            return false;
        }
        result = vigem_target_x360_register_notification(m_client, target, notification,
                                                         &m_slots[index].feedback);
        if (!VIGEM_SUCCESS(result)) {
            static_cast<void>(vigem_target_remove(m_client, target));
            vigem_target_free(target);
            if (error)
                *error = describeError(result);
            return false;
        }
        m_slots[index].target = target;
        return true;
    }

    static void CALLBACK notification(PVIGEM_CLIENT, PVIGEM_TARGET, const UCHAR largeMotor,
                                      const UCHAR smallMotor, const UCHAR, LPVOID userData) {
        auto *context = static_cast<FeedbackContext *>(userData);
        if (!context || !context->owner)
            return;
        context->owner->recordFeedback(context->slot, largeMotor, smallMotor);
    }

    void recordFeedback(const std::uint8_t slot, const std::uint8_t largeMotor,
                        const std::uint8_t smallMotor) {
        AgentGamepadFeedback feedback{slot, static_cast<std::uint16_t>(largeMotor * 257U),
                                      static_cast<std::uint16_t>(smallMotor * 257U), 0};
        std::lock_guard lock(m_feedbackMutex);
        const auto previous =
            std::find_if(m_feedback.begin(), m_feedback.end(),
                         [slot](const auto &candidate) { return candidate.slot == slot; });
        if (previous == m_feedback.end())
            m_feedback.push_back(feedback);
        else
            *previous = feedback;
    }

    void remove(const std::uint8_t index) {
        auto &slot = m_slots[index];
        if (!slot.target)
            return;
        vigem_target_x360_unregister_notification(slot.target);
        if (m_client)
            static_cast<void>(vigem_target_remove(m_client, slot.target));
        vigem_target_free(slot.target);
        slot.target = nullptr;
    }

    PVIGEM_CLIENT m_client = nullptr;
    AgentGamepadBackendInfo m_info{false, QStringLiteral("ViGEmBus / Xbox 360"),
                                   QStringLiteral("Windows 虚拟手柄后端尚未初始化。")};
    std::array<Slot, 4> m_slots;
    std::mutex m_feedbackMutex;
    std::vector<AgentGamepadFeedback> m_feedback;
};

#endif

#endif

#ifdef Q_OS_LINUX

constexpr std::uint32_t xboxButton(const unsigned short code) {
    switch (code) {
    case BTN_DPAD_UP:
        return 0x0001;
    case BTN_DPAD_DOWN:
        return 0x0002;
    case BTN_DPAD_LEFT:
        return 0x0004;
    case BTN_DPAD_RIGHT:
        return 0x0008;
    case BTN_START:
        return 0x0010;
    case BTN_SELECT:
        return 0x0020;
    case BTN_THUMBL:
        return 0x0040;
    case BTN_THUMBR:
        return 0x0080;
    case BTN_TL:
        return 0x0100;
    case BTN_TR:
        return 0x0200;
    case BTN_MODE:
        return 0x0400;
    case BTN_SOUTH:
        return 0x1000;
    case BTN_EAST:
        return 0x2000;
    case BTN_X:
        return 0x4000;
    case BTN_Y:
        return 0x8000;
    default:
        return 0;
    }
}

static_assert(xboxButton(BTN_X) == 0x4000);
static_assert(xboxButton(BTN_Y) == 0x8000);

std::int16_t scaleAxis(const int value, const input_absinfo &range, const bool invert = false) {
    if (range.maximum <= range.minimum)
        return 0;
    const auto numerator = static_cast<std::int64_t>(value - range.minimum) * 65535;
    int scaled = static_cast<int>(numerator / (range.maximum - range.minimum)) - 32768;
    scaled = std::clamp(scaled, -32768, 32767);
    if (!invert)
        return static_cast<std::int16_t>(scaled);
    return scaled == -32768 ? 32767 : static_cast<std::int16_t>(-scaled);
}

std::uint8_t scaleTrigger(const int value, const input_absinfo &range) {
    if (range.maximum <= range.minimum)
        return 0;
    return static_cast<std::uint8_t>(
        std::clamp(static_cast<int>(static_cast<std::int64_t>(value - range.minimum) * 255 /
                                    (range.maximum - range.minimum)),
                   0, 255));
}

class EvdevSource final : public AgentGamepadSource {
  public:
    ~EvdevSource() override {
        for (auto &device : m_devices)
            if (device.fd >= 0)
                ::close(device.fd);
    }

    AgentGamepadBackendInfo info() const override {
        return {QFileInfo(QStringLiteral("/dev/input")).isDir(), QStringLiteral("Linux evdev"),
                QFileInfo(QStringLiteral("/dev/input")).isDir()
                    ? QString{}
                    : QStringLiteral("系统没有 /dev/input；无法读取物理手柄。")};
    }

    std::array<std::optional<AgentGamepadState>, 4> poll() override {
        scan();
        std::array<std::optional<AgentGamepadState>, 4> result;
        for (std::size_t index = 0; index < m_devices.size(); ++index) {
            auto &device = m_devices[index];
            if (device.fd < 0)
                continue;
            input_event event{};
            ssize_t bytes = 0;
            while ((bytes = ::read(device.fd, &event, sizeof(event))) == sizeof(event))
                consume(device, event);
            if (bytes < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                device.state.connected = false;
                result[index] = device.state;
                ::close(device.fd);
                device.fd = -1;
                device.path.clear();
                continue;
            }
            result[index] = device.state;
        }
        return result;
    }

    void applyFeedback(const AgentGamepadFeedback &) override {
        // EV_FF upload/playback is device-specific. State transport remains
        // active even when a physical Linux controller has no force feedback.
    }

  private:
    struct Device {
        int fd = -1;
        QString path;
        AgentGamepadState state;
        std::array<input_absinfo, ABS_MAX + 1> axes{};
    };

    void scan() {
        if (++m_scanTicks % 125 != 1)
            return;
        const auto paths =
            QDir(QStringLiteral("/dev/input"))
                .entryList({QStringLiteral("event*")}, QDir::System | QDir::Files, QDir::Name);
        for (const auto &name : paths) {
            const QString path = QStringLiteral("/dev/input/") + name;
            if (std::any_of(m_devices.begin(), m_devices.end(),
                            [&path](const Device &device) { return device.path == path; }))
                continue;
            const auto freeSlot = std::find_if(m_devices.begin(), m_devices.end(),
                                               [](const Device &device) { return device.fd < 0; });
            if (freeSlot == m_devices.end() && m_devices.size() >= 4)
                break;
            const int fd =
                ::open(path.toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0)
                continue;
            unsigned long keys[(KEY_MAX / (8 * sizeof(unsigned long))) + 1]{};
            if (::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0 ||
                (keys[BTN_SOUTH / (8 * sizeof(unsigned long))] &
                 (1UL << (BTN_SOUTH % (8 * sizeof(unsigned long))))) == 0) {
                ::close(fd);
                continue;
            }
            Device device;
            device.fd = fd;
            device.path = path;
            device.state.slot = static_cast<std::uint8_t>(
                freeSlot == m_devices.end() ? m_devices.size()
                                            : std::distance(m_devices.begin(), freeSlot));
            device.state.connected = true;
            for (int axis = 0; axis <= ABS_MAX; ++axis)
                static_cast<void>(::ioctl(fd, EVIOCGABS(axis), &device.axes[axis]));
            device.state.leftX = scaleAxis(device.axes[ABS_X].value, device.axes[ABS_X]);
            device.state.leftY = scaleAxis(device.axes[ABS_Y].value, device.axes[ABS_Y], true);
            device.state.rightX = scaleAxis(device.axes[ABS_RX].value, device.axes[ABS_RX]);
            device.state.rightY = scaleAxis(device.axes[ABS_RY].value, device.axes[ABS_RY], true);
            device.state.leftTrigger = scaleTrigger(device.axes[ABS_Z].value, device.axes[ABS_Z]);
            device.state.rightTrigger =
                scaleTrigger(device.axes[ABS_RZ].value, device.axes[ABS_RZ]);
            unsigned long pressed[(KEY_MAX / (8 * sizeof(unsigned long))) + 1]{};
            if (::ioctl(fd, EVIOCGKEY(sizeof(pressed)), pressed) >= 0) {
                for (unsigned short code = 0; code <= KEY_MAX; ++code) {
                    if ((pressed[code / (8 * sizeof(unsigned long))] &
                         (1UL << (code % (8 * sizeof(unsigned long))))) != 0)
                        device.state.buttons |= xboxButton(code);
                }
            }
            if (freeSlot == m_devices.end())
                m_devices.push_back(std::move(device));
            else
                *freeSlot = std::move(device);
        }
    }

    static void consume(Device &device, const input_event &event) {
        if (event.type == EV_KEY) {
            const auto button = xboxButton(event.code);
            if (event.value)
                device.state.buttons |= button;
            else
                device.state.buttons &= ~button;
            return;
        }
        if (event.type != EV_ABS)
            return;
        switch (event.code) {
        case ABS_X:
            device.state.leftX = scaleAxis(event.value, device.axes[ABS_X]);
            break;
        case ABS_Y:
            device.state.leftY = scaleAxis(event.value, device.axes[ABS_Y], true);
            break;
        case ABS_RX:
            device.state.rightX = scaleAxis(event.value, device.axes[ABS_RX]);
            break;
        case ABS_RY:
            device.state.rightY = scaleAxis(event.value, device.axes[ABS_RY], true);
            break;
        case ABS_Z:
            device.state.leftTrigger = scaleTrigger(event.value, device.axes[ABS_Z]);
            break;
        case ABS_RZ:
            device.state.rightTrigger = scaleTrigger(event.value, device.axes[ABS_RZ]);
            break;
        case ABS_HAT0X:
            device.state.buttons &= ~(0x0004U | 0x0008U);
            device.state.buttons |= event.value < 0 ? 0x0004U : event.value > 0 ? 0x0008U : 0;
            break;
        case ABS_HAT0Y:
            device.state.buttons &= ~(0x0001U | 0x0002U);
            device.state.buttons |= event.value < 0 ? 0x0001U : event.value > 0 ? 0x0002U : 0;
            break;
        default:
            break;
        }
    }

    std::vector<Device> m_devices;
    std::uint32_t m_scanTicks = 0;
};

class UinputSink final : public AgentGamepadSink {
  public:
    ~UinputSink() override {
        releaseAll();
    }

    AgentGamepadBackendInfo info() const override {
        const int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            return {
                false, QStringLiteral("Linux uinput"),
                QStringLiteral("无法打开 /dev/uinput；请加载 uinput 模块并授予 PlaDesk 写权限。")};
        ::close(fd);
        return {true, QStringLiteral("Linux uinput / Xbox 360"), {}};
    }

    bool apply(const AgentGamepadState &state, QString *error) override {
        if (state.slot >= m_fds.size())
            return false;
        if (!state.connected) {
            destroy(state.slot);
            return true;
        }
        if (m_fds[state.slot] < 0 && !create(state.slot, error))
            return false;
        const int fd = m_fds[state.slot];
        for (const auto &[code, mask] : kButtons)
            emitEvent(fd, EV_KEY, code, (state.buttons & mask) != 0);
        emitEvent(fd, EV_ABS, ABS_X, state.leftX);
        emitEvent(fd, EV_ABS, ABS_Y, state.leftY == -32768 ? 32767 : -state.leftY);
        emitEvent(fd, EV_ABS, ABS_RX, state.rightX);
        emitEvent(fd, EV_ABS, ABS_RY, state.rightY == -32768 ? 32767 : -state.rightY);
        emitEvent(fd, EV_ABS, ABS_Z, state.leftTrigger);
        emitEvent(fd, EV_ABS, ABS_RZ, state.rightTrigger);
        emitEvent(fd, EV_SYN, SYN_REPORT, 0);
        return true;
    }

    void releaseAll() noexcept override {
        for (std::uint8_t slot = 0; slot < m_fds.size(); ++slot)
            destroy(slot);
    }
    std::vector<AgentGamepadFeedback> takeFeedback() override {
        return {};
    }

  private:
    static constexpr std::array<std::pair<unsigned short, std::uint32_t>, 15> kButtons{{
        {BTN_DPAD_UP, 0x0001},
        {BTN_DPAD_DOWN, 0x0002},
        {BTN_DPAD_LEFT, 0x0004},
        {BTN_DPAD_RIGHT, 0x0008},
        {BTN_START, 0x0010},
        {BTN_SELECT, 0x0020},
        {BTN_THUMBL, 0x0040},
        {BTN_THUMBR, 0x0080},
        {BTN_TL, 0x0100},
        {BTN_TR, 0x0200},
        {BTN_MODE, 0x0400},
        {BTN_SOUTH, 0x1000},
        {BTN_EAST, 0x2000},
        {BTN_X, 0x4000},
        {BTN_Y, 0x8000},
    }};

    bool create(const std::uint8_t slot, QString *error) {
        const int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            if (error)
                *error = info().error;
            return false;
        }
        ::ioctl(fd, UI_SET_EVBIT, EV_KEY);
        for (const auto &[code, mask] : kButtons) {
            (void)mask;
            ::ioctl(fd, UI_SET_KEYBIT, code);
        }
        ::ioctl(fd, UI_SET_EVBIT, EV_ABS);
        for (const int axis : {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ})
            ::ioctl(fd, UI_SET_ABSBIT, axis);
        for (const int axis : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) {
            uinput_abs_setup absolute{};
            absolute.code = static_cast<std::uint16_t>(axis);
            absolute.absinfo.minimum = -32768;
            absolute.absinfo.maximum = 32767;
            absolute.absinfo.flat = 512;
            ::ioctl(fd, UI_ABS_SETUP, &absolute);
        }
        for (const int axis : {ABS_Z, ABS_RZ}) {
            uinput_abs_setup trigger{};
            trigger.code = static_cast<std::uint16_t>(axis);
            trigger.absinfo.minimum = 0;
            trigger.absinfo.maximum = 255;
            ::ioctl(fd, UI_ABS_SETUP, &trigger);
        }
        uinput_setup setup{};
        setup.id.bustype = BUS_USB;
        setup.id.vendor = 0x045e;
        setup.id.product = 0x028e;
        std::snprintf(setup.name, UINPUT_MAX_NAME_SIZE, "PlaDesk Xbox 360 Controller %u", slot + 1);
        if (::ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ::ioctl(fd, UI_DEV_CREATE) < 0) {
            if (error)
                *error = QStringLiteral("创建 Linux 虚拟手柄失败：%1")
                             .arg(QString::fromLocal8Bit(std::strerror(errno)));
            ::close(fd);
            return false;
        }
        m_fds[slot] = fd;
        return true;
    }

    static void emitEvent(const int fd, const unsigned short type, const unsigned short code,
                          const int value) noexcept {
        input_event event{};
        event.type = type;
        event.code = code;
        event.value = value;
        const ssize_t written = ::write(fd, &event, sizeof(event));
        (void)written;
    }

    void destroy(const std::uint8_t slot) noexcept {
        if (m_fds[slot] < 0)
            return;
        ::ioctl(m_fds[slot], UI_DEV_DESTROY);
        ::close(m_fds[slot]);
        m_fds[slot] = -1;
    }

    std::array<int, 4> m_fds{-1, -1, -1, -1};
};

#endif

} // namespace

std::unique_ptr<AgentGamepadSource> AgentGamepadSource::createNative() {
#ifdef Q_OS_WIN
    return std::make_unique<XInputSource>();
#elif defined(Q_OS_LINUX)
    return std::make_unique<EvdevSource>();
#else
    return std::make_unique<UnsupportedSource>();
#endif
}

std::unique_ptr<AgentGamepadSink> AgentGamepadSink::createNative() {
#ifdef Q_OS_WIN
#ifdef REMOTE_HAS_VIGEM_GAMEPAD
    return std::make_unique<VigemSink>();
#else
    return std::make_unique<UnsupportedSink>();
#endif
#elif defined(Q_OS_LINUX)
    return std::make_unique<UinputSink>();
#else
    return std::make_unique<UnsupportedSink>();
#endif
}

} // namespace remote::agent
