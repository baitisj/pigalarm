#pragma once

/*
 * ui_kbd: a full-screen text entry with a large on-screen keyboard (Wi-Fi passwords and names,
 * the time server, ...). LVGL task only (hold the display lock).
 */

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called with the text when OK (or the keyboard's check key) is pressed; not on cancel. */
typedef void (*ui_kbd_done_cb_t)(const char *text, void *user);

/* Open the entry over everything. password: dots, with a SHOW / HIDE button. max_len: at most
 * this many characters (0: no limit). */
void ui_kbd_open(const char *title, const char *hint, const char *initial, bool password, size_t max_len,
                 ui_kbd_done_cb_t on_ok, void *user);

/* Close it without calling back (e.g. when the screen saver starts). */
void ui_kbd_close(void);

#ifdef __cplusplus
}
#endif
