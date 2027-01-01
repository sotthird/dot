#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "radio.h"
#include "wifi_nets.h"

/* Wi-Fi: remembers several networks, joins whichever is in range, and switches on request.
 * Everything here may be called from any task. Without DOT_WIFI it is all inert. */

/* Why a network could not be joined. */
typedef enum {
    WIFI_FAIL_NONE,
    WIFI_FAIL_PASSWORD,
    WIFI_FAIL_NOT_FOUND, /* out of range, or 5 GHz only */
    WIFI_FAIL_OTHER,     /* the access point refused, or gave no address */
} wifi_fail_t;

typedef struct {
    radio_state_t state;
    char current[WIFI_SSID_MAX + 1]; /* the network joined, or being joined; "" for none */
    wifi_fail_t fail;                /* how the last network asked for by name failed */
    char fail_ssid[WIFI_SSID_MAX + 1];
    int count;
    char ssids[WIFI_NETS_MAX][WIFI_SSID_MAX + 1]; /* most recently used first */
} wifi_snapshot_t;

/* Load the saved networks and start joining. Failures are logged, not fatal. */
void wifi_start(void);

/* Padding is zeroed, so two snapshots can be compared with memcmp(). */
void wifi_get(wifi_snapshot_t* out);
radio_state_t wifi_state(void);
bool wifi_has_networks(void);

/* Remember a network. False if the list is full, a value is too long, or flash fails. */
bool wifi_add(const char* ssid, const char* pass);
/* Switch to a saved network now. If it fails, wifi_get() says why and the device goes back to
 * another one. False if the network is not saved. */
bool wifi_join(const char* ssid);
bool wifi_forget(const char* ssid);

/* A network in range. */
typedef enum {
    WIFI_OPEN,
    WIFI_PERSONAL,
    WIFI_UNUSABLE /* wants a user name, or too old */
} wifi_kind_t;

typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    int8_t rssi;
    wifi_kind_t kind;
} wifi_nearby_t;

#define WIFI_NEARBY_MAX 24

/* Look for networks in range, without leaving the one in use. */
bool wifi_scan(void);
/* Copy what the last look found, strongest first, and return how many; -1 while still looking. */
int wifi_nearby(wifi_nearby_t out[WIFI_NEARBY_MAX]);
