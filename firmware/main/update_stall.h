#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Notices a download that no longer moves: ESP-IDF reports a dead connection as "in progress".
 * Plain C, so it can be checked off the device. */
#define UPDATE_STALL_MS 60000

typedef struct {
    int bytes;
    int64_t since_ms; /* when `bytes` was first seen; 0 before the start */
} update_stall_t;

/* Call with how much has arrived so far. True once that has not grown for UPDATE_STALL_MS. */
static inline bool update_stalled(update_stall_t* s, int bytes, int64_t now_ms) {
    if (s->since_ms == 0 || bytes != s->bytes) {
        s->bytes = bytes;
        s->since_ms = now_ms;
        return false;
    }
    return now_ms - s->since_ms >= UPDATE_STALL_MS;
}
