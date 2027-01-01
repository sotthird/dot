#pragma once

#include <stdbool.h>

/* Firmware updates from the project's GitHub releases, over Wi-Fi. The device looks once a day and
 * installs only when asked. Only a release build looks: one with apps or settings of its own would
 * be replaced by the standard one. Without DOT_UPDATE it is all inert.
 *
 * A newly installed version is on trial until it has heard from GitHub, which shows that it can
 * still be updated. If it restarts before that, or cannot within ten minutes, the device goes back
 * to the version before. */

typedef enum {
    UPDATE_NONE, /* up to date, or not known yet */
    UPDATE_AVAILABLE,
    UPDATE_DOWNLOADING,
    UPDATE_FAILED, /* the download; the running version is untouched and it can be tried again */
    UPDATE_RESTARTING,
} update_state_t;

typedef struct {
    update_state_t state;
    int percent;      /* while downloading */
    bool rolled_back; /* this version was installed before, and did not pass its trial */
    char version[16]; /* the one on offer */
} update_snapshot_t;

/* Call every second or so from the UI task: looks for updates and ends trials when it is time. */
void update_poll(void);

/* Padding is zeroed, so two snapshots can be compared with memcmp(). Any task. */
void update_get(update_snapshot_t* out);
/* Download the version on offer, then restart into it. */
void update_install(void);
/* The version running now. */
const char* update_running_version(void);
