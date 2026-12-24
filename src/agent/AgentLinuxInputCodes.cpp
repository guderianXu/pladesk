#include "agent/AgentLinuxInputCodes.h"

#include <linux/input-event-codes.h>

#include <array>

namespace remote::agent {

uint agentLinuxKeyCode(const std::uint16_t usage) noexcept {
    if (usage >= 0x04 && usage <= 0x1d) {
        static constexpr std::array<uint, 26> letters{
            KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
            KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
            KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z};
        return letters.at(usage - 0x04);
    }
    if (usage >= 0x1e && usage <= 0x26)
        return KEY_1 + (usage - 0x1e);
    if (usage >= 0x3a && usage <= 0x45)
        return KEY_F1 + (usage - 0x3a);
    if (usage >= 0x59 && usage <= 0x61) {
        static constexpr std::array<uint, 9> keypad{KEY_KP1, KEY_KP2, KEY_KP3,
                                                    KEY_KP4, KEY_KP5, KEY_KP6,
                                                    KEY_KP7, KEY_KP8, KEY_KP9};
        return keypad.at(usage - 0x59);
    }
    switch (usage) {
    case 0x27: return KEY_0;
    case 0x28: return KEY_ENTER;
    case 0x29: return KEY_ESC;
    case 0x2a: return KEY_BACKSPACE;
    case 0x2b: return KEY_TAB;
    case 0x2c: return KEY_SPACE;
    case 0x2d: return KEY_MINUS;
    case 0x2e: return KEY_EQUAL;
    case 0x2f: return KEY_LEFTBRACE;
    case 0x30: return KEY_RIGHTBRACE;
    case 0x31: return KEY_BACKSLASH;
    case 0x33: return KEY_SEMICOLON;
    case 0x34: return KEY_APOSTROPHE;
    case 0x35: return KEY_GRAVE;
    case 0x36: return KEY_COMMA;
    case 0x37: return KEY_DOT;
    case 0x38: return KEY_SLASH;
    case 0x39: return KEY_CAPSLOCK;
    case 0x46: return KEY_SYSRQ;
    case 0x47: return KEY_SCROLLLOCK;
    case 0x48: return KEY_PAUSE;
    case 0x49: return KEY_INSERT;
    case 0x4a: return KEY_HOME;
    case 0x4b: return KEY_PAGEUP;
    case 0x4c: return KEY_DELETE;
    case 0x4d: return KEY_END;
    case 0x4e: return KEY_PAGEDOWN;
    case 0x4f: return KEY_RIGHT;
    case 0x50: return KEY_LEFT;
    case 0x51: return KEY_DOWN;
    case 0x52: return KEY_UP;
    case 0x53: return KEY_NUMLOCK;
    case 0x54: return KEY_KPSLASH;
    case 0x55: return KEY_KPASTERISK;
    case 0x56: return KEY_KPMINUS;
    case 0x57: return KEY_KPPLUS;
    case 0x58: return KEY_KPENTER;
    case 0x62: return KEY_KP0;
    case 0x63: return KEY_KPDOT;
    case 0xe0: return KEY_LEFTCTRL;
    case 0xe1: return KEY_LEFTSHIFT;
    case 0xe2: return KEY_LEFTALT;
    case 0xe3: return KEY_LEFTMETA;
    case 0xe4: return KEY_RIGHTCTRL;
    case 0xe5: return KEY_RIGHTSHIFT;
    case 0xe6: return KEY_RIGHTALT;
    case 0xe7: return KEY_RIGHTMETA;
    default: return 0;
    }
}

uint agentLinuxButtonCode(const AgentPointerButton button) noexcept {
    switch (button) {
    case AgentPointerButton::Primary: return BTN_LEFT;
    case AgentPointerButton::Middle: return BTN_MIDDLE;
    case AgentPointerButton::Secondary: return BTN_RIGHT;
    case AgentPointerButton::Back: return BTN_SIDE;
    case AgentPointerButton::Forward: return BTN_EXTRA;
    }
    return 0;
}

} // namespace remote::agent
