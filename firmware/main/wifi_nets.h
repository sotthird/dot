#pragma once

#include <stdbool.h>
#include <string.h>

/* The networks the device remembers, most recently used first, and which of them to try next.
 * Plain data and pure functions, so they are easy to test; the caller owns the list. */
#define WIFI_NETS_MAX 8
#define WIFI_SSID_MAX 32
#define WIFI_PASS_MAX 64

typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    char pass[WIFI_PASS_MAX + 1]; /* empty for an open network */
    /* About the current round of attempts; meaningless once stored */
    bool visible;
    bool tried;
} wifi_net_t;

typedef struct {
    int count;
    wifi_net_t nets[WIFI_NETS_MAX];
} wifi_nets_t;

static inline int wifi_nets_find(const wifi_nets_t* l, const char* ssid) {
    for (int i = 0; i < l->count; i++)
        if (strcmp(l->nets[i].ssid, ssid) == 0)
            return i;
    return -1;
}

/* Remember a network, or change the password of one already known, which keeps its place. A new one
 * goes last: it has not been used yet. False if a value is too long or the list is full. */
static inline bool wifi_nets_add(wifi_nets_t* l, const char* ssid, const char* pass) {
    if (!ssid[0] || strlen(ssid) > WIFI_SSID_MAX || strlen(pass) > WIFI_PASS_MAX)
        return false;
    int i = wifi_nets_find(l, ssid);
    if (i < 0) {
        if (l->count >= WIFI_NETS_MAX)
            return false;
        i = l->count++;
    }
    memset(&l->nets[i], 0, sizeof(l->nets[i]));
    strcpy(l->nets[i].ssid, ssid);
    strcpy(l->nets[i].pass, pass);
    return true;
}

static inline bool wifi_nets_remove(wifi_nets_t* l, const char* ssid) {
    int i = wifi_nets_find(l, ssid);
    if (i < 0)
        return false;
    l->count--;
    memmove(&l->nets[i], &l->nets[i + 1], (size_t)(l->count - i) * sizeof(l->nets[0]));
    memset(&l->nets[l->count], 0, sizeof(l->nets[0])); /* leave no password behind */
    return true;
}

/* Move a network that was just joined to the front. True if the order changed. */
static inline bool wifi_nets_promote(wifi_nets_t* l, const char* ssid) {
    int i = wifi_nets_find(l, ssid);
    if (i <= 0)
        return false;
    wifi_net_t used = l->nets[i];
    memmove(&l->nets[1], &l->nets[0], (size_t)i * sizeof(l->nets[0]));
    l->nets[0] = used;
    return true;
}

static inline void wifi_nets_new_round(wifi_nets_t* l) {
    for (int i = 0; i < l->count; i++) l->nets[i].visible = l->nets[i].tried = false;
}

/* The next network to try: the most recently used of those in range. With none left, the last used
 * one is tried unseen, as a hidden network never shows up in a scan. -1 when the round is over. */
static inline int wifi_nets_next(const wifi_nets_t* l) {
    for (int i = 0; i < l->count; i++)
        if (l->nets[i].visible && !l->nets[i].tried)
            return i;
    return l->count > 0 && !l->nets[0].tried ? 0 : -1;
}
