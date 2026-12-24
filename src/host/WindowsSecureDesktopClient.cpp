#include "host/WindowsSecureDesktopClient.h"

#ifdef _WIN32

#include "agent/AgentInputInjector.h"
#include "host/WindowsSecureDesktopShared.h"

#include <QMutexLocker>
#include <QString>

#include <algorithm>
#include <cstring>

namespace remote::host {
namespace {

LONG atomicRead(volatile LONG *value) noexcept {
    return InterlockedCompareExchange(value, 0, 0);
}

struct InputDesktopObservation {
    bool known = false;
    bool isDefault = false;
};

InputDesktopObservation inputDesktopObservation() noexcept {
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop)
        return {};
    std::array<wchar_t, 128> name{};
    DWORD required = 0;
    const bool named = GetUserObjectInformationW(desktop, UOI_NAME, name.data(),
                                                 static_cast<DWORD>(name.size() * sizeof(wchar_t)),
                                                 &required) != FALSE;
    CloseDesktop(desktop);
    return {named, named && _wcsicmp(name.data(), L"Default") == 0};
}

} // namespace

WindowsSecureDesktopClient &WindowsSecureDesktopClient::instance() {
    static WindowsSecureDesktopClient client;
    return client;
}

WindowsSecureDesktopClient::~WindowsSecureDesktopClient() {
    QMutexLocker lock(&m_mutex);
    closeLocked();
}

void WindowsSecureDesktopClient::configure(std::array<std::uint8_t, 32> nonce) {
    QMutexLocker lock(&m_mutex);
    closeLocked();
    m_nonce = nonce;
}

bool WindowsSecureDesktopClient::openLocked() {
    if (m_view) {
        const auto *state = static_cast<const WindowsSecureDesktopSharedState *>(m_view);
        if (state->magic == WindowsSecureDesktopSharedState::Magic &&
            state->version == WindowsSecureDesktopSharedState::Version)
            return true;
        closeLocked();
    }
    if (std::none_of(m_nonce.cbegin(), m_nonce.cend(),
                     [](const std::uint8_t byte) { return byte != 0; }))
        return false;
    const std::wstring name = windowsSecureDesktopMappingName(m_nonce);
    m_mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name.c_str());
    if (!m_mapping)
        return false;
    m_view = MapViewOfFile(m_mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0,
                           WindowsSecureDesktopMappingBytes);
    if (!m_view) {
        CloseHandle(m_mapping);
        m_mapping = nullptr;
        return false;
    }
    const auto *state = static_cast<const WindowsSecureDesktopSharedState *>(m_view);
    if (state->magic != WindowsSecureDesktopSharedState::Magic ||
        state->version != WindowsSecureDesktopSharedState::Version ||
        state->headerBytes != offsetof(WindowsSecureDesktopSharedState, pixels) ||
        state->maximumFrameBytes != WindowsSecureDesktopSharedState::MaximumFrameBytes) {
        closeLocked();
        return false;
    }
    return true;
}

void WindowsSecureDesktopClient::closeLocked() {
    if (m_view)
        UnmapViewOfFile(m_view);
    if (m_mapping)
        CloseHandle(m_mapping);
    m_view = nullptr;
    m_mapping = nullptr;
}

bool WindowsSecureDesktopClient::active() {
    const InputDesktopObservation desktop = inputDesktopObservation();
    QMutexLocker lock(&m_mutex);
    return remote::agent::AgentWindowsInputRoutingPolicy::useSecureBridge(
        openLocked(), desktop.known, desktop.isDefault);
}

QImage WindowsSecureDesktopClient::latestFrame() {
    QMutexLocker lock(&m_mutex);
    if (!openLocked())
        return {};
    auto *state = static_cast<WindowsSecureDesktopSharedState *>(m_view);
    for (int attempt = 0; attempt < 3; ++attempt) {
        const LONG before = atomicRead(&state->frameSequence);
        if (before == 0 || (before & 1) != 0)
            continue;
        MemoryBarrier();
        const LONG width = state->width;
        const LONG height = state->height;
        const LONG stride = state->stride;
        const LONG bytes = state->frameBytes;
        if (width <= 0 || height <= 0 || width > 16'384 || height > 16'384 || stride != width * 4 ||
            bytes != stride * height ||
            static_cast<std::size_t>(bytes) > WindowsSecureDesktopSharedState::MaximumFrameBytes)
            return {};
        QImage image(width, height, QImage::Format_ARGB32);
        if (image.isNull() || image.bytesPerLine() != stride)
            return {};
        std::memcpy(image.bits(), state->pixels, static_cast<std::size_t>(bytes));
        MemoryBarrier();
        const LONG after = atomicRead(&state->frameSequence);
        if (before == after && (after & 1) == 0) {
            image.setDevicePixelRatio(1.0);
            return image;
        }
    }
    return {};
}

bool WindowsSecureDesktopClient::sendInput(const remote::agent::AgentInputMessage &message) {
    QMutexLocker lock(&m_mutex);
    if (!openLocked())
        return false;
    WindowsSecureInputRecord record;
    QString unicodeText;
    using namespace remote::agent;
    switch (message.type) {
    case AgentInputType::PointerMove:
        record = {static_cast<LONG>(WindowsSecureInputType::PointerMove), message.pointerMove.x,
                  message.pointerMove.y};
        break;
    case AgentInputType::PointerButton:
        record = {static_cast<LONG>(WindowsSecureInputType::PointerButton),
                  static_cast<LONG>(message.pointerButton.button),
                  static_cast<LONG>(message.pointerButton.action),
                  message.pointerButton.buttons,
                  message.pointerButton.x,
                  message.pointerButton.y};
        break;
    case AgentInputType::Wheel:
        record = {static_cast<LONG>(WindowsSecureInputType::Wheel), message.wheel.horizontal,
                  message.wheel.vertical, message.wheel.x, message.wheel.y};
        break;
    case AgentInputType::Key:
        record = {static_cast<LONG>(WindowsSecureInputType::Key), message.key.usage,
                  message.key.modifiers, static_cast<LONG>(message.key.action)};
        break;
    case AgentInputType::Text:
        unicodeText = QString::fromUtf8(message.text.utf8);
        if (unicodeText.isEmpty())
            return false;
        break;
    case AgentInputType::ReleaseAll:
        return false;
    }

    auto *state = static_cast<WindowsSecureDesktopSharedState *>(m_view);
    const LONG write = atomicRead(&state->inputWrite);
    const LONG read = atomicRead(&state->inputRead);
    if (write < 0 || read < 0 || write >= static_cast<LONG>(state->InputCapacity) ||
        read >= static_cast<LONG>(state->InputCapacity))
        return false;
    const LONG capacity = static_cast<LONG>(state->InputCapacity);
    const LONG used = (write - read + capacity) % capacity;
    const LONG freeRecords = capacity - used - 1;
    const LONG required = unicodeText.isEmpty() ? 1 : unicodeText.size();
    if (required <= 0 || required > freeRecords)
        return false;
    LONG next = write;
    if (unicodeText.isEmpty()) {
        state->inputs[next] = record;
        next = (next + 1) % capacity;
    } else {
        for (const QChar unit : unicodeText) {
            state->inputs[next] = {static_cast<LONG>(WindowsSecureInputType::Unicode),
                                   static_cast<LONG>(unit.unicode())};
            next = (next + 1) % capacity;
        }
    }
    MemoryBarrier();
    InterlockedExchange(&state->inputWrite, next);
    return true;
}

} // namespace remote::host

#endif
