#include "setup_link.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "apps/usage/usage_standalone.h"
#include "sdkconfig.h"
#include "serial_link.h"
#include "settings.h"
#include "wifi.h"

static int hex_digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

/* Decode up to '|' or the end into `out`, terminated. Returns what follows, or NULL if it is not
 * hex, does not fit or holds a NUL. */
static const char* unhex(const char* in, char* out, size_t size) {
    size_t n = 0;
    while (*in && *in != '|') {
        int high = hex_digit(in[0]);
        int low = high < 0 ? -1 : hex_digit(in[1]);
        if (low < 0 || (high | low) == 0 || n + 1 >= size)
            return NULL;
        out[n++] = (char)(high << 4 | low);
        in += 2;
    }
    out[n] = '\0';
    return in;
}

static void hex(const char* in, char* out) {
    for (; *in; in++, out += 2) sprintf(out, "%02x", (unsigned char)*in);
    *out = '\0';
}

static bool add_network(const char* arg) {
    char ssid[WIFI_SSID_MAX + 1], pass[WIFI_PASS_MAX + 1];
    const char* rest = unhex(arg, ssid, sizeof(ssid));
    if (!rest || *rest != '|')
        return false;
    rest = unhex(rest + 1, pass, sizeof(pass));
    return rest && !*rest && wifi_add(ssid, pass);
}

static bool join_network(const char* arg) {
    char ssid[WIFI_SSID_MAX + 1];
    const char* rest = unhex(arg, ssid, sizeof(ssid));
    return rest && !*rest && wifi_join(ssid);
}

static void send_status(void) {
#if CONFIG_DOT_WIFI
    static const char* const STATES[] = {
        [RADIO_OFF] = "off", [RADIO_WORKING] = "joining", [RADIO_CONNECTED] = "connected"};
#else
    static const char* const STATES[] = {"unsupported", "unsupported", "unsupported"};
#endif
    static const char* const FAILS[] = {[WIFI_FAIL_NONE] = "none",
                                        [WIFI_FAIL_PASSWORD] = "password",
                                        [WIFI_FAIL_NOT_FOUND] = "not_found",
                                        [WIFI_FAIL_OTHER] = "other"};
    static const char* const TOKENS[] = {[USAGE_TOKEN_UNSUPPORTED] = "unsupported",
                                         [USAGE_TOKEN_NONE] = "none",
                                         [USAGE_TOKEN_UNTESTED] = "untested",
                                         [USAGE_TOKEN_TESTING] = "testing",
                                         [USAGE_TOKEN_OK] = "ok",
                                         [USAGE_TOKEN_BAD] = "rejected",
                                         [USAGE_TOKEN_UNREACHABLE] = "unreachable"};
    static wifi_snapshot_t wifi; /* serial task only, and large for its stack */
    wifi_get(&wifi);
    char current[2 * WIFI_SSID_MAX + 1], failed[2 * WIFI_SSID_MAX + 1];
    hex(wifi.current, current);
    hex(wifi.fail_ssid, failed);
    char line[224];
    snprintf(line, sizeof(line), "CFG:STATUS|%s|%s|%s|%s|%s\n", STATES[wifi.state], current,
             FAILS[wifi.fail], failed, TOKENS[usage_standalone_token()]);
    serial_link_send(line);
}

static void send_network(const char* ssid, int rssi, const char* kind, bool saved) {
    char name[2 * WIFI_SSID_MAX + 1], line[112];
    hex(ssid, name);
    snprintf(line, sizeof(line), "CFG:NET|%s|%d|%s|%d\n", name, rssi, kind, saved);
    serial_link_send(line);
}

static void send_nearby(void) {
    static const char* const KINDS[] = {
        [WIFI_OPEN] = "open", [WIFI_PERSONAL] = "personal", [WIFI_UNUSABLE] = "unusable"};
    static wifi_nearby_t near[WIFI_NEARBY_MAX]; /* serial task only, and large for its stack */
    static wifi_snapshot_t wifi;
    int n = wifi_nearby(near);
    if (n < 0) {
        serial_link_send("CFG:NEARBY|busy\n");
        return;
    }
    wifi_get(&wifi);
    bool seen[WIFI_NETS_MAX] = {0};
    for (int i = 0; i < n; i++) {
        bool saved = false;
        for (int j = 0; j < wifi.count; j++)
            if (strcmp(wifi.ssids[j], near[i].ssid) == 0)
                saved = seen[j] = true;
        send_network(near[i].ssid, near[i].rssi, KINDS[near[i].kind], saved);
    }
    int total = n;
    for (int j = 0; j < wifi.count; j++) {
        if (seen[j])
            continue;
        send_network(wifi.ssids[j], 0, "personal", true);
        total++;
    }
    char line[32];
    snprintf(line, sizeof(line), "CFG:NEARBY|%d\n", total);
    serial_link_send(line);
}

/* The rest of `line` if it starts with `key` and a '|', else NULL. */
static const char* value_of(const char* line, const char* key) {
    size_t n = strlen(key);
    return strncmp(line, key, n) == 0 && line[n] == '|' ? line + n + 1 : NULL;
}

void setup_link_handle(const char* arg) {
    bool ok = false;
    const char* key;
    const char* value;
    if (strcmp(arg, "STATUS") == 0) {
        send_status();
        return;
    }
    if (strcmp(arg, "NEARBY") == 0) {
        send_nearby();
        return;
    }
    if ((value = value_of(arg, key = "wifi_add"))) {
        ok = add_network(value);
    } else if ((value = value_of(arg, key = "wifi_join"))) {
        ok = join_network(value);
    } else if ((value = value_of(arg, key = SETTING_CLAUDE_TOKEN))) {
        ok = settings_set(SETTING_CLAUDE_TOKEN, value);
        if (ok)
            usage_standalone_token_changed();
    } else if (strcmp(arg, key = "wifi_scan") == 0) {
        ok = wifi_scan();
    } else if (strcmp(arg, key = "token_test") == 0) {
        usage_standalone_test_token();
        ok = true;
    } else {
        serial_link_send("CFG:ERR\n");
        return;
    }
    char line[32];
    snprintf(line, sizeof(line), "CFG:%s|%s\n", ok ? "OK" : "ERR", key);
    serial_link_send(line);
}
