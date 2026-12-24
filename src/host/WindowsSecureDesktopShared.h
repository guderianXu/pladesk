#pragma once

#ifdef _WIN32

#include <windows.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace remote::host {

enum class WindowsSecureInputType : LONG {
    PointerMove = 1,
    PointerButton = 2,
    Wheel = 3,
    Key = 4,
    Unicode = 5,
};

struct WindowsSecureInputRecord {
    LONG type = 0;
    LONG a = 0;
    LONG b = 0;
    LONG c = 0;
    LONG d = 0;
    LONG e = 0;
};

struct WindowsSecureDesktopSharedState {
    static constexpr std::uint32_t Magic = 0x31424453U; // SDB1
    static constexpr std::uint32_t Version = 1;
    static constexpr std::size_t InputCapacity = 128;
    static constexpr std::size_t MaximumFrameBytes = 64U * 1024U * 1024U;

    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t headerBytes = 0;
    std::uint32_t maximumFrameBytes = 0;
    volatile LONG frameSequence = 0;
    LONG width = 0;
    LONG height = 0;
    LONG stride = 0;
    LONG frameBytes = 0;
    volatile LONG inputWrite = 0;
    volatile LONG inputRead = 0;
    WindowsSecureInputRecord inputs[InputCapacity]{};
    std::uint8_t pixels[1]{};
};

inline constexpr std::size_t WindowsSecureDesktopMappingBytes =
    offsetof(WindowsSecureDesktopSharedState, pixels) +
    WindowsSecureDesktopSharedState::MaximumFrameBytes;

[[nodiscard]] inline std::wstring
windowsSecureDesktopMappingName(const std::array<std::uint8_t, 32> &nonce) {
    constexpr wchar_t Hex[] = L"0123456789abcdef";
    std::wstring name = L"Local\\RemoteHost.SecureDesktop.";
    name.reserve(name.size() + nonce.size() * 2);
    for (const std::uint8_t byte : nonce) {
        name.push_back(Hex[byte >> 4U]);
        name.push_back(Hex[byte & 0x0fU]);
    }
    return name;
}

} // namespace remote::host

#endif
