#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maps a Linux evdev keycode on the US layout to the printable ASCII byte
 * (0x21..0x7e) it contributes to a fixed Direct Network key, or 0 when the key
 * does not produce an accepted character (including space). Shift/Caps Lock are
 * interpreted like a physical keyboard: letters follow Shift XOR Caps Lock, while
 * number-row and punctuation symbols follow Shift only. */
int tr_panel_keycode_to_key_char(uint32_t keycode, bool shift, bool caps);

#ifdef __cplusplus
}
#endif
