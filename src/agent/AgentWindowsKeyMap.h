#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace remote::agent {

struct AgentWindowsKeyInput {
    std::uint16_t scanCode = 0;
    bool extended = false;
    bool keyUp = false;
};

namespace AgentWindowsKeyMap {
namespace detail {

// USB HID Keyboard/Keypad page (0x07) to Windows Scan 1 Make codes:
// https://learn.microsoft.com/en-us/windows/win32/inputdev/about-keyboard-input#scan-codes
// Keep non-alphanumeric usages explicit: 0x32 is a real key, not a table gap.
[[nodiscard]] constexpr std::uint16_t makeCode(const std::uint16_t usage) noexcept {
    constexpr std::array<std::uint16_t, 26> letters{
        0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17,
        0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13,
        0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d, 0x15, 0x2c};
    if (usage >= 0x04 && usage <= 0x1d)
        return letters[usage - 0x04];
    if (usage >= 0x1e && usage <= 0x27) // 1 through 9, then 0.
        return static_cast<std::uint16_t>(0x02 + usage - 0x1e);
    if (usage >= 0x3a && usage <= 0x43) // F1 through F10.
        return static_cast<std::uint16_t>(0x3b + usage - 0x3a);
    if (usage >= 0x68 && usage <= 0x72) // F13 through F23.
        return static_cast<std::uint16_t>(0x64 + usage - 0x68);

    switch (usage) {
    case 0x28: return 0x1c;   // Return (not keypad Enter).
    case 0x29: return 0x01;   // Escape.
    case 0x2a: return 0x0e;   // Backspace.
    case 0x2b: return 0x0f;   // Tab.
    case 0x2c: return 0x39;   // Space.
    case 0x2d: return 0x0c;   // - _
    case 0x2e: return 0x0d;   // = +
    case 0x2f: return 0x1a;   // [ {
    case 0x30: return 0x1b;   // ] }
    case 0x31: return 0x2b;   // Backslash/pipe.
    case 0x32: return 0x2b;   // Non-US hash/tilde shares the set-1 position.
    case 0x33: return 0x27;   // ; :
    case 0x34: return 0x28;   // Apostrophe/quote.
    case 0x35: return 0x29;   // Grave/tilde.
    case 0x36: return 0x33;   // , <
    case 0x37: return 0x34;   // . >
    case 0x38: return 0x35;   // / ?
    case 0x39: return 0x3a;   // Caps Lock.
    case 0x44: return 0x57;   // F11.
    case 0x45: return 0x58;   // F12.
    case 0x46: return 0xe037; // Print Screen.
    case 0x47: return 0x46;   // Scroll Lock.
    // Pause (0x48) needs an E1 sequence, not one E0-prefixed scan-code event.
    case 0x49: return 0xe052; // Insert.
    case 0x4a: return 0xe047; // Home.
    case 0x4b: return 0xe049; // Page Up.
    case 0x4c: return 0xe053; // Delete.
    case 0x4d: return 0xe04f; // End.
    case 0x4e: return 0xe051; // Page Down.
    case 0x4f: return 0xe04d; // Right.
    case 0x50: return 0xe04b; // Left.
    case 0x51: return 0xe050; // Down.
    case 0x52: return 0xe048; // Up.
    case 0x53: return 0xe045; // Num Lock uses Windows' extended-key form.
    case 0x54: return 0xe035; // Keypad divide.
    case 0x55: return 0x37;   // Keypad multiply.
    case 0x56: return 0x4a;   // Keypad subtract.
    case 0x57: return 0x4e;   // Keypad add.
    case 0x58: return 0xe01c; // Keypad Enter.
    case 0x59: return 0x4f;   // Keypad 1 / End.
    case 0x5a: return 0x50;   // Keypad 2 / Down.
    case 0x5b: return 0x51;   // Keypad 3 / Page Down.
    case 0x5c: return 0x4b;   // Keypad 4 / Left.
    case 0x5d: return 0x4c;   // Keypad 5.
    case 0x5e: return 0x4d;   // Keypad 6 / Right.
    case 0x5f: return 0x47;   // Keypad 7 / Home.
    case 0x60: return 0x48;   // Keypad 8 / Up.
    case 0x61: return 0x49;   // Keypad 9 / Page Up.
    case 0x62: return 0x52;   // Keypad 0 / Insert.
    case 0x63: return 0x53;   // Keypad decimal / Delete.
    case 0x64: return 0x56;   // Non-US backslash/pipe.
    case 0x65: return 0xe05d; // Application/menu.
    case 0x67: return 0x59;   // Keypad equals.
    case 0x73: return 0x76;   // F24.
    case 0xe0: return 0x1d;   // Left Ctrl.
    case 0xe1: return 0x2a;   // Left Shift.
    case 0xe2: return 0x38;   // Left Alt.
    case 0xe3: return 0xe05b; // Left Windows.
    case 0xe4: return 0xe01d; // Right Ctrl.
    case 0xe5: return 0x36;   // Right Shift is not extended.
    case 0xe6: return 0xe038; // Right Alt.
    case 0xe7: return 0xe05c; // Right Windows.
    default: return 0;
    }
}

} // namespace detail

// Press/repeat and release always retain the same physical key identity.
// KEYBDINPUT represents E0 using KEYEVENTF_EXTENDEDKEY, not in wScan itself:
// https://learn.microsoft.com/en-us/windows/win32/api/winuser/ns-winuser-keybdinput
[[nodiscard]] constexpr std::optional<AgentWindowsKeyInput>
keyInput(const std::uint16_t usage, const bool released) noexcept {
    const auto code = detail::makeCode(usage);
    if (code == 0)
        return std::nullopt;
    return AgentWindowsKeyInput{static_cast<std::uint16_t>(code & 0xff),
                                (code & 0xff00) == 0xe000, released};
}

} // namespace AgentWindowsKeyMap
} // namespace remote::agent
