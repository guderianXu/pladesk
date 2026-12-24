#pragma once

#ifdef _WIN32

#include <windows.h>

#include <array>
#include <cstdint>
#include <string>

namespace remote::host {

class WindowsSecureDesktopServer final {
  public:
    WindowsSecureDesktopServer(std::array<std::uint8_t, 32> nonce, std::wstring clientSid);
    ~WindowsSecureDesktopServer();
    WindowsSecureDesktopServer(const WindowsSecureDesktopServer &) = delete;
    WindowsSecureDesktopServer &operator=(const WindowsSecureDesktopServer &) = delete;

    [[nodiscard]] bool open() noexcept;
    void run(HANDLE stopEvent) noexcept;

  private:
    [[nodiscard]] bool capture() noexcept;
    void processInput() noexcept;
    [[nodiscard]] bool inject(const struct WindowsSecureInputRecord &record) noexcept;
    void close() noexcept;

    std::array<std::uint8_t, 32> m_nonce{};
    std::wstring m_clientSid;
    HANDLE m_mapping = nullptr;
    void *m_view = nullptr;
    HDC m_screenDc = nullptr;
    HDC m_memoryDc = nullptr;
    HBITMAP m_bitmap = nullptr;
    void *m_bitmapBits = nullptr;
    int m_width = 0;
    int m_height = 0;
};

} // namespace remote::host

#endif
