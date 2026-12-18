#include "tr_panel_keymap.h"

#include <stddef.h>

enum {
    TR_EV_1 = 2,
    TR_EV_0 = 11,
    TR_EV_MINUS = 12,
    TR_EV_EQUAL = 13,
    TR_EV_Q = 16,
    TR_EV_P = 25,
    TR_EV_LEFTBRACE = 26,
    TR_EV_RIGHTBRACE = 27,
    TR_EV_A = 30,
    TR_EV_L = 38,
    TR_EV_SEMICOLON = 39,
    TR_EV_APOSTROPHE = 40,
    TR_EV_GRAVE = 41,
    TR_EV_BACKSLASH = 43,
    TR_EV_Z = 44,
    TR_EV_M = 50,
    TR_EV_COMMA = 51,
    TR_EV_DOT = 52,
    TR_EV_SLASH = 53,
    TR_EV_KPASTERISK = 55,
    TR_EV_KP7 = 71,
    TR_EV_KP9 = 73,
    TR_EV_KPMINUS = 74,
    TR_EV_KP4 = 75,
    TR_EV_KP6 = 77,
    TR_EV_KPPLUS = 78,
    TR_EV_KP1 = 79,
    TR_EV_KP3 = 81,
    TR_EV_KP0 = 82,
    TR_EV_KPDOT = 83,
    TR_EV_KPSLASH = 98,
};

int tr_panel_keycode_to_key_char(uint32_t keycode, bool shift, bool caps) {
    static const char k_digits_unshifted[] = "1234567890";
    static const char k_digits_shifted[]   = "!@#$%^&*()";
    static const char k_row_q[] = "qwertyuiop"; /* KEY_Q..KEY_P 16..25 */
    static const char k_row_a[] = "asdfghjkl";  /* KEY_A..KEY_L 30..38 */
    static const char k_row_z[] = "zxcvbnm";    /* KEY_Z..KEY_M 44..50 */

    if (keycode >= TR_EV_1 && keycode <= TR_EV_0) {
        size_t i = (size_t)(keycode - TR_EV_1);
        return (int)(unsigned char)(shift ? k_digits_shifted[i] : k_digits_unshifted[i]);
    }

    if (keycode >= TR_EV_Q && keycode <= TR_EV_P) {
        char c = k_row_q[keycode - TR_EV_Q];
        return (shift != caps) ? (int)(c - 'a' + 'A') : (int)c;
    }
    if (keycode >= TR_EV_A && keycode <= TR_EV_L) {
        char c = k_row_a[keycode - TR_EV_A];
        return (shift != caps) ? (int)(c - 'a' + 'A') : (int)c;
    }
    if (keycode >= TR_EV_Z && keycode <= TR_EV_M) {
        char c = k_row_z[keycode - TR_EV_Z];
        return (shift != caps) ? (int)(c - 'a' + 'A') : (int)c;
    }

    /* Keypad digits always produce plain digits regardless of Shift/Caps Lock. */
    if (keycode == TR_EV_KP0) return '0';
    if (keycode >= TR_EV_KP1 && keycode <= TR_EV_KP3) return (int)('1' + (keycode - TR_EV_KP1));
    if (keycode >= TR_EV_KP4 && keycode <= TR_EV_KP6) return (int)('4' + (keycode - TR_EV_KP4));
    if (keycode >= TR_EV_KP7 && keycode <= TR_EV_KP9) return (int)('7' + (keycode - TR_EV_KP7));

    switch (keycode) {
    case TR_EV_MINUS:      return shift ? '_' : '-';
    case TR_EV_EQUAL:      return shift ? '+' : '=';
    case TR_EV_LEFTBRACE:  return shift ? '{' : '[';
    case TR_EV_RIGHTBRACE: return shift ? '}' : ']';
    case TR_EV_BACKSLASH:  return shift ? '|' : '\\';
    case TR_EV_SEMICOLON:  return shift ? ':' : ';';
    case TR_EV_APOSTROPHE: return shift ? '"' : '\'';
    case TR_EV_GRAVE:      return shift ? '~' : '`';
    case TR_EV_COMMA:      return shift ? '<' : ',';
    case TR_EV_DOT:        return shift ? '>' : '.';
    case TR_EV_SLASH:      return shift ? '?' : '/';
    case TR_EV_KPASTERISK: return '*';
    case TR_EV_KPMINUS:    return '-';
    case TR_EV_KPPLUS:     return '+';
    case TR_EV_KPDOT:      return '.';
    case TR_EV_KPSLASH:    return '/';
    default:               return 0;
    }
}
