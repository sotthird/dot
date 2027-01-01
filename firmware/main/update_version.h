#pragma once

#include <stdbool.h>
#include <stdio.h>

/* Version numbers of releases, plain C so they can be checked off the device. */

/* Read `v1.2.3`, with nothing after it. */
static inline bool update_version_parse(const char* text, unsigned out[3]) {
    int end = 0;
    return sscanf(text, "v%3u.%3u.%3u%n", &out[0], &out[1], &out[2], &end) == 3 && end > 0 &&
           text[end] == '\0';
}

/* Whether release `latest` is newer than release `current`. False if either is not a release. */
static inline bool update_version_newer(const char* latest, const char* current) {
    unsigned a[3], b[3];
    if (!update_version_parse(latest, a) || !update_version_parse(current, b))
        return false;
    for (int i = 0; i < 3; i++)
        if (a[i] != b[i])
            return a[i] > b[i];
    return false;
}
