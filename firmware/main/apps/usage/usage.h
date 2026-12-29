#pragma once

#include "app.h"
#include "usage_standalone.h"

extern const app_t usage_app;

/* A tap: ask whoever is feeding the app, host or device, for a fresh reading. Call from the LVGL
 * task. */
usage_refresh_t usage_refresh(uint32_t* wait_s);
