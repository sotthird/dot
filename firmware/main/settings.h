#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Settings the user gives the device over USB (`dot-host setup`) instead of building them in. Kept
 * in flash (NVS), not in the firmware image. Wi-Fi networks have a list of their own, in wifi.c. */
#define SETTING_CLAUDE_TOKEN "claude_tok"
/* The one network that earlier firmware kept; wifi.c moves it into its list */
#define SETTING_OLD_WIFI_SSID "wifi_ssid"
#define SETTING_OLD_WIFI_PASS "wifi_pass"

/* Open the flash storage, erasing it only if it is unusable. Call once, before anything reads a
 * setting. */
void settings_init(void);

/* Copy the stored value into `out`, else `fallback` (may be NULL for ""). True if one is stored. */
bool settings_get(const char* key, char* out, size_t size, const char* fallback);

/* Store `value`; an empty value forgets the setting. False for an unknown key or a flash error. */
bool settings_set(const char* key, const char* value);
