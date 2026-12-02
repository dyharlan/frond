#ifndef FROND_BUILT_IN_KEYBOARD_MAPPING_H
#define FROND_BUILT_IN_KEYBOARD_MAPPING_H
#include "DeviceControls.h"

// The game controller covers the TG50's keyboard while attached, so host keys go to the pad:
// arrows, Z/X for A/B, A/S for X/Y, Q Home, W Menu, H the Hold slide.
inline KeyId clieGamepadHostKey(SDL_Scancode scan) {
    switch (scan) {
        case SDL_SCANCODE_UP: return keyIdPadUp;
        case SDL_SCANCODE_DOWN: return keyIdPadDown;
        case SDL_SCANCODE_LEFT: return keyIdPadLeft;
        case SDL_SCANCODE_RIGHT: return keyIdPadRight;
        case SDL_SCANCODE_Z: return keyIdPadA;
        case SDL_SCANCODE_X: return keyIdPadB;
        case SDL_SCANCODE_A: return keyIdPadX;
        case SDL_SCANCODE_S: return keyIdPadY;
        case SDL_SCANCODE_Q: return keyIdPadHome;
        case SDL_SCANCODE_W: return keyIdPadMenu;
        case SDL_SCANCODE_H: return keyIdPadHold;
        default: return keyInvalid;
    }
}

// The Psion Revo's keyboard from the host's, by key position (the Revo's own layout, UK or US, makes
// the characters). Alt is Fn, the Menu key Menu; keys the Revo only has under Fn aren't mapped.
inline KeyId revoHostKey(SDL_Scancode scan) {
    constexpr std::string_view letters[] = {
        "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m",
        "n", "o", "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z"
    };
    constexpr std::string_view digits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};
    std::string_view name;
    if (scan >= SDL_SCANCODE_A && scan <= SDL_SCANCODE_Z) name = letters[scan - SDL_SCANCODE_A];
    else if (scan >= SDL_SCANCODE_1 && scan <= SDL_SCANCODE_0) name = digits[scan - SDL_SCANCODE_1];
    else switch (scan) {
        case SDL_SCANCODE_ESCAPE: name = "esc"; break;
        case SDL_SCANCODE_BACKSPACE: case SDL_SCANCODE_DELETE: name = "del"; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: name = "enter"; break;
        case SDL_SCANCODE_TAB: name = "tab"; break;
        case SDL_SCANCODE_SPACE: name = "space"; break;
        case SDL_SCANCODE_APOSTROPHE: name = "quote"; break;
        case SDL_SCANCODE_COMMA: name = "comma"; break;
        case SDL_SCANCODE_PERIOD: name = "dot"; break;
        case SDL_SCANCODE_LSHIFT: name = "lshift"; break;
        case SDL_SCANCODE_RSHIFT: name = "rshift"; break;
        case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: name = "ctrl"; break;
        case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: name = "fn"; break;
        case SDL_SCANCODE_APPLICATION: case SDL_SCANCODE_MENU: case SDL_SCANCODE_F1: name = "menu"; break;
        case SDL_SCANCODE_UP: name = "up"; break;
        case SDL_SCANCODE_DOWN: name = "down"; break;
        case SDL_SCANCODE_LEFT: name = "left"; break;
        case SDL_SCANCODE_RIGHT: name = "right"; break;
        default: return keyInvalid;
    }
    const int index = revoKeyIndex(RevoLegends::uk, name);
    return index < 0 ? keyInvalid : revoArtKey(revoArt(RevoLegends::uk).keys[index]);
}

inline KeyId builtInKeyboardKey(const DeviceControlProfile& profile, SDL_Scancode scan) {
    if (profile.style != DeviceControlStyle::tg50) return keyInvalid;
    switch (scan) {
        case SDL_SCANCODE_CAPSLOCK: return tg50Key(2,0);
        case SDL_SCANCODE_TAB: return tg50Key(3,0);
        case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return tg50Key(4,0);
        case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return tg50Key(5,0);
        case SDL_SCANCODE_LALT: return tg50Key(6,0);
        case SDL_SCANCODE_RALT: return tg50Key(7,0);
        case SDL_SCANCODE_Q: return tg50Key(2,1);
        case SDL_SCANCODE_W: return tg50Key(2,2);
        case SDL_SCANCODE_E: return tg50Key(2,3);
        case SDL_SCANCODE_R: return tg50Key(2,4);
        case SDL_SCANCODE_T: return tg50Key(2,5);
        case SDL_SCANCODE_Y: return tg50Key(3,1);
        case SDL_SCANCODE_U: return tg50Key(3,2);
        case SDL_SCANCODE_I: return tg50Key(3,3);
        case SDL_SCANCODE_O: return tg50Key(3,4);
        case SDL_SCANCODE_P: return tg50Key(3,5);
        case SDL_SCANCODE_A: return tg50Key(4,1);
        case SDL_SCANCODE_S: return tg50Key(4,2);
        case SDL_SCANCODE_D: return tg50Key(4,3);
        case SDL_SCANCODE_F: return tg50Key(4,4);
        case SDL_SCANCODE_G: return tg50Key(4,5);
        case SDL_SCANCODE_H: return tg50Key(2,6);
        case SDL_SCANCODE_J: return tg50Key(3,6);
        case SDL_SCANCODE_K: return tg50Key(4,6);
        case SDL_SCANCODE_L: return tg50Key(5,6);
        case SDL_SCANCODE_Z: return tg50Key(5,1);
        case SDL_SCANCODE_X: return tg50Key(5,2);
        case SDL_SCANCODE_C: return tg50Key(5,3);
        case SDL_SCANCODE_V: return tg50Key(5,4);
        case SDL_SCANCODE_B: return tg50Key(5,5);
        case SDL_SCANCODE_N: return tg50Key(6,1);
        case SDL_SCANCODE_M: return tg50Key(6,2);
        case SDL_SCANCODE_SPACE: return tg50Key(7,1);
        case SDL_SCANCODE_MINUS: return tg50Key(7,2);
        case SDL_SCANCODE_COMMA: return tg50Key(6,3);
        case SDL_SCANCODE_PERIOD: return tg50Key(6,4);
        case SDL_SCANCODE_UP: return tg50Key(6,5);
        case SDL_SCANCODE_DOWN: return tg50Key(6,6);
        case SDL_SCANCODE_LEFT: return tg50Key(7,3);
        case SDL_SCANCODE_RIGHT: return tg50Key(7,4);
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return tg50Key(7,5);
        case SDL_SCANCODE_BACKSPACE: return tg50Key(7,6);
        default: return keyInvalid;
    }
}
#endif
