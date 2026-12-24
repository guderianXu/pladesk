#include "host/WindowsSecureDesktopServer.h"

#ifdef _WIN32

#include "agent/AgentWindowsKeyMap.h"
#include "host/WindowsSecureDesktopShared.h"

#include <sddl.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace remote::host {
namespace {

LONG atomicRead(volatile LONG *value) noexcept {
    return InterlockedCompareExchange(value, 0, 0);
}

} // namespace

WindowsSecureDesktopServer::WindowsSecureDesktopServer(std::array<std::uint8_t, 32> nonce,
                                                       std::wstring clientSid)
    : m_nonce(nonce), m_clientSid(std::move(clientSid)) {}

WindowsSecureDesktopServer::~WindowsSecureDesktopServer() {
    close();
}

bool WindowsSecureDesktopServer::open() noexcept {
    close();
    if (m_clientSid.empty() || std::none_of(m_nonce.cbegin(), m_nonce.cend(),
                                            [](const std::uint8_t byte) { return byte != 0; }))
        return false;
    const std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GRGW;;;" + m_clientSid + L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                              &descriptor, nullptr))
        return false;
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.lpSecurityDescriptor = descriptor;
    const std::wstring name = windowsSecureDesktopMappingName(m_nonce);
    const DWORD high = static_cast<DWORD>(WindowsSecureDesktopMappingBytes >> 32U);
    const DWORD low = static_cast<DWORD>(WindowsSecureDesktopMappingBytes & 0xffffffffU);
    m_mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, high, low,
                                   name.c_str());
    LocalFree(descriptor);
    if (!m_mapping || GetLastError() == ERROR_ALREADY_EXISTS) {
        close();
        return false;
    }
    m_view = MapViewOfFile(m_mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0,
                           WindowsSecureDesktopMappingBytes);
    if (!m_view) {
        close();
        return false;
    }
    std::memset(m_view, 0, offsetof(WindowsSecureDesktopSharedState, pixels));
    auto *state = static_cast<WindowsSecureDesktopSharedState *>(m_view);
    state->magic = WindowsSecureDesktopSharedState::Magic;
    state->version = WindowsSecureDesktopSharedState::Version;
    state->headerBytes = offsetof(WindowsSecureDesktopSharedState, pixels);
    state->maximumFrameBytes = WindowsSecureDesktopSharedState::MaximumFrameBytes;
    return true;
}

void WindowsSecureDesktopServer::run(const HANDLE stopEvent) noexcept {
    if (!m_view || !stopEvent)
        return;
    ULONGLONG nextCapture = 0;
    while (WaitForSingleObject(stopEvent, 0) == WAIT_TIMEOUT) {
        processInput();
        const ULONGLONG now = GetTickCount64();
        if (now >= nextCapture) {
            static_cast<void>(capture());
            nextCapture = now + 50;
        }
        WaitForSingleObject(stopEvent, 5);
    }
}

bool WindowsSecureDesktopServer::capture() noexcept {
    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    if (width <= 0 || height <= 0 || width > 16'384 || height > 16'384 ||
        static_cast<std::uint64_t>(width) * height * 4U >
            WindowsSecureDesktopSharedState::MaximumFrameBytes)
        return false;
    if (!m_screenDc)
        m_screenDc = GetDC(nullptr);
    if (!m_screenDc)
        return false;
    if (!m_bitmap || width != m_width || height != m_height) {
        if (m_memoryDc)
            DeleteDC(m_memoryDc);
        if (m_bitmap)
            DeleteObject(m_bitmap);
        m_memoryDc = CreateCompatibleDC(m_screenDc);
        m_bitmap = nullptr;
        m_bitmapBits = nullptr;
        if (!m_memoryDc)
            return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        m_bitmap = CreateDIBSection(m_screenDc, &info, DIB_RGB_COLORS, &m_bitmapBits, nullptr, 0);
        if (!m_bitmap || !m_bitmapBits)
            return false;
        if (!SelectObject(m_memoryDc, m_bitmap)) {
            DeleteDC(m_memoryDc);
            DeleteObject(m_bitmap);
            m_memoryDc = nullptr;
            m_bitmap = nullptr;
            m_bitmapBits = nullptr;
            return false;
        }
        m_width = width;
        m_height = height;
    }
    if (!BitBlt(m_memoryDc, 0, 0, width, height, m_screenDc, x, y, SRCCOPY | CAPTUREBLT))
        return false;
    auto *state = static_cast<WindowsSecureDesktopSharedState *>(m_view);
    InterlockedIncrement(&state->frameSequence);
    MemoryBarrier();
    state->width = width;
    state->height = height;
    state->stride = width * 4;
    state->frameBytes = state->stride * height;
    std::memcpy(state->pixels, m_bitmapBits, static_cast<std::size_t>(state->frameBytes));
    MemoryBarrier();
    InterlockedIncrement(&state->frameSequence);
    return true;
}

void WindowsSecureDesktopServer::processInput() noexcept {
    std::array<wchar_t, 64> desktop{};
    DWORD desktopBytes = 0;
    if (!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop.data(),
                                   static_cast<DWORD>(desktop.size() * sizeof(wchar_t)),
                                   &desktopBytes) ||
        _wcsicmp(desktop.data(), L"Winlogon") != 0)
        return;
    auto *state = static_cast<WindowsSecureDesktopSharedState *>(m_view);
    LONG read = atomicRead(&state->inputRead);
    const LONG write = atomicRead(&state->inputWrite);
    if (read < 0 || write < 0 || read >= static_cast<LONG>(state->InputCapacity) ||
        write >= static_cast<LONG>(state->InputCapacity))
        return;
    while (read != write) {
        const WindowsSecureInputRecord record = state->inputs[read];
        static_cast<void>(inject(record));
        read = (read + 1) % static_cast<LONG>(state->InputCapacity);
        InterlockedExchange(&state->inputRead, read);
    }
}

bool WindowsSecureDesktopServer::inject(const WindowsSecureInputRecord &record) noexcept {
    INPUT input{};
    const auto type = static_cast<WindowsSecureInputType>(record.type);
    if (type == WindowsSecureInputType::Key) {
        if (record.a < 0 || record.a > UINT16_MAX || record.c < 0 || record.c > 2)
            return false;
        const auto mapped = remote::agent::AgentWindowsKeyMap::keyInput(
            static_cast<std::uint16_t>(record.a), record.c == 0);
        if (!mapped)
            return false;
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = mapped->scanCode;
        input.ki.dwFlags = KEYEVENTF_SCANCODE | (mapped->extended ? KEYEVENTF_EXTENDEDKEY : 0) |
                           (mapped->keyUp ? KEYEVENTF_KEYUP : 0);
        return SendInput(1, &input, sizeof(input)) == 1;
    }
    if (type == WindowsSecureInputType::Unicode) {
        if (record.a <= 0 || record.a > UINT16_MAX)
            return false;
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = static_cast<WORD>(record.a);
        input.ki.dwFlags = KEYEVENTF_UNICODE;
        if (SendInput(1, &input, sizeof(input)) != 1)
            return false;
        input.ki.dwFlags |= KEYEVENTF_KEYUP;
        return SendInput(1, &input, sizeof(input)) == 1;
    }
    input.type = INPUT_MOUSE;
    if (type == WindowsSecureInputType::PointerMove) {
        if (record.a < 0 || record.a > UINT16_MAX || record.b < 0 || record.b > UINT16_MAX)
            return false;
        input.mi.dx = record.a;
        input.mi.dy = record.b;
        input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    } else if (type == WindowsSecureInputType::PointerButton) {
        if (record.a < 1 || record.a > 5 || record.b < 0 || record.b > 1 || record.d < 0 ||
            record.d > UINT16_MAX || record.e < 0 || record.e > UINT16_MAX)
            return false;
        input.mi.dx = record.d;
        input.mi.dy = record.e;
        input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
        const bool down = record.b == 1;
        switch (record.a) {
        case 1:
            input.mi.dwFlags |= down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
            break;
        case 2:
            input.mi.dwFlags |= down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
            break;
        case 3:
            input.mi.dwFlags |= down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
            break;
        case 4:
            input.mi.dwFlags |= down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
            input.mi.mouseData = XBUTTON1;
            break;
        case 5:
            input.mi.dwFlags |= down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
            input.mi.mouseData = XBUTTON2;
            break;
        }
    } else if (type == WindowsSecureInputType::Wheel) {
        if (record.a < -120 || record.a > 120 || record.b < -120 || record.b > 120 ||
            (record.a == 0 && record.b == 0) || record.c < 0 || record.c > UINT16_MAX ||
            record.d < 0 || record.d > UINT16_MAX)
            return false;
        input.mi.dx = record.c;
        input.mi.dy = record.d;
        input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK |
                           (record.b != 0 ? MOUSEEVENTF_WHEEL : MOUSEEVENTF_HWHEEL);
        input.mi.mouseData =
            static_cast<DWORD>((record.b != 0 ? record.b : record.a) * WHEEL_DELTA);
    } else {
        return false;
    }
    return SendInput(1, &input, sizeof(input)) == 1;
}

void WindowsSecureDesktopServer::close() noexcept {
    if (m_memoryDc)
        DeleteDC(m_memoryDc);
    if (m_bitmap)
        DeleteObject(m_bitmap);
    if (m_screenDc)
        ReleaseDC(nullptr, m_screenDc);
    if (m_view) {
        auto *state = static_cast<WindowsSecureDesktopSharedState *>(m_view);
        InterlockedExchange(reinterpret_cast<volatile LONG *>(&state->magic), 0);
        MemoryBarrier();
        UnmapViewOfFile(m_view);
    }
    if (m_mapping)
        CloseHandle(m_mapping);
    m_bitmap = nullptr;
    m_memoryDc = nullptr;
    m_screenDc = nullptr;
    m_bitmapBits = nullptr;
    m_view = nullptr;
    m_mapping = nullptr;
    m_width = 0;
    m_height = 0;
}

} // namespace remote::host

#endif
