/* The screen mirror: the P4's screen in a web browser on the same Wi-Fi, with taps and drags sent
   back as touches (Jeff, 2026-12-16). A small page served on port 80 polls the screen as changed
   tiles; the format is in mirror_codec.h. On/off and an optional password are kept in NVS
   (namespace "mirror") and set from Settings (ui_mirror.c) or the bench console (pig mirror). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Load the saved settings, hook the display and start the web server. Call once, after the
   display and Wi-Fi are up (needs the default event loop and esp_netif), without the display
   lock held. */
esp_err_t screen_mirror_start(void);

bool screen_mirror_enabled(void);

/* Turn the mirror on or off (saved). Off answers the page with "mirror is off" and drops its
   touches; nothing is copied from the screen. Safe from any task, including LVGL's. */
esp_err_t screen_mirror_set_enabled(bool on);

bool screen_mirror_has_password(void);

/* Set the password the browser asks for (any user name), or "" for none (saved). At most
   SCREEN_MIRROR_PASS_MAX characters. */
#define SCREEN_MIRROR_PASS_MAX 32
esp_err_t screen_mirror_set_password(const char *pass);

/* "http://192.168.1.23/" while Wi-Fi has an address, else "" */
void screen_mirror_url(char *buf, size_t n);

/* One status line for "pig show": on/off, password set, URL, viewers */
void screen_mirror_log_status(void);

/* The bench console's "pig mirror ..." lines; args is the text after "pig mirror" */
void screen_mirror_console(const char *args);

#ifdef __cplusplus
}
#endif
