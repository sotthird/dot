#pragma once

/* LVGL task: show the saved Wi-Fi networks over whatever is on screen. Tap one to switch to it,
 * hold it to forget it. Closes by itself when left alone. Does nothing without DOT_WIFI. */
void wifi_ui_open(void);
