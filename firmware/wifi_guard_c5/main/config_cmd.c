#include "config_cmd.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool word_eq(const char *a, size_t alen, const char *b)
{
    if (strlen(b) != alen) return false;
    for (size_t i = 0; i < alen; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

static bool copy_token(char *dst, size_t dst_len, const char *src, size_t n)
{
    if (n == 0 || n >= dst_len) return false;
    memcpy(dst, src, n);
    dst[n] = '\0';
    return true;
}

bool wg_cmd_parse(const char *line, wg_cmd_t *out, char *err, size_t err_len)
{
    memset(out, 0, sizeof(*out));
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    const char *w = p;
    while (*p && *p != ' ' && *p != '\t') p++;
    size_t wlen = (size_t)(p - w);
    if (wlen == 0) {
        snprintf(err, err_len, "empty command");
        return false;
    }
    while (*p == ' ' || *p == '\t') p++;

    if (word_eq(w, wlen, "SET")) {
        const char *k = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        size_t klen = (size_t)(p - k);
        while (*p == ' ' || *p == '\t') p++;
        const char *v = p;
        size_t vlen = strlen(v);
        while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) vlen--;
        if (klen == 0 || vlen == 0) {
            snprintf(err, err_len, "usage: SET <key> <value>");
            return false;
        }
        if (!copy_token(out->key, sizeof(out->key), k, klen) || !copy_token(out->value, sizeof(out->value), v, vlen)) {
            snprintf(err, err_len, "key or value too long");
            return false;
        }
        out->kind = WG_CMD_SET;
        return true;
    }

    static const struct { const char *name; wg_cmd_kind_t kind; } plain[] = {
        {"GET", WG_CMD_GET}, {"SAVE", WG_CMD_SAVE}, {"RESET", WG_CMD_RESET}, {"REBOOT", WG_CMD_REBOOT},
    };
    for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++) {
        if (word_eq(w, wlen, plain[i].name)) {
            if (*p != '\0') {
                snprintf(err, err_len, "%s takes no arguments", plain[i].name);
                return false;
            }
            out->kind = plain[i].kind;
            return true;
        }
    }
    snprintf(err, err_len, "unknown command (GET, SET, SAVE, RESET, REBOOT)");
    return false;
}

static bool parse_uint(const char *s, uint32_t *out)
{
    if (*s == '\0') return false;
    uint32_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        if (v > (UINT32_MAX - (uint32_t)(*s - '0')) / 10) return false;
        v = v * 10 + (uint32_t)(*s - '0');
    }
    *out = v;
    return true;
}

static bool parse_bool(const char *s, bool *out)
{
    static const char *yes[] = {"true", "on", "1"};
    static const char *no[] = {"false", "off", "0"};
    for (size_t i = 0; i < 3; i++) {
        if (word_eq(s, strlen(s), yes[i])) { *out = true; return true; }
        if (word_eq(s, strlen(s), no[i])) { *out = false; return true; }
    }
    return false;
}

bool wg_cfg_set(wg_config_t *cfg, const char *key, const char *value, char *err, size_t err_len)
{
    wg_config_t t = *cfg;
    uint32_t u = 0;
    bool b = false;

    if (strcmp(key, "heartbeat_seconds") == 0) {
        if (!parse_uint(value, &u)) { snprintf(err, err_len, "heartbeat_seconds must be a whole number"); return false; }
        t.heartbeat_seconds = u;
    } else if (strcmp(key, "channel_dwell_ms") == 0) {
        if (!parse_uint(value, &u)) { snprintf(err, err_len, "channel_dwell_ms must be a whole number"); return false; }
        t.channel_dwell_ms = u;
    } else if (strcmp(key, "wifi_enabled") == 0 || strcmp(key, "wifi_band_24") == 0 || strcmp(key, "wifi_band_5") == 0) {
        if (!parse_bool(value, &b)) { snprintf(err, err_len, "%s must be true or false", key); return false; }
        if (strcmp(key, "wifi_enabled") == 0) t.wifi_enabled = b;
        else if (strcmp(key, "wifi_band_24") == 0) t.wifi_band_24 = b;
        else t.wifi_band_5 = b;
    } else if (strcmp(key, "device_id") == 0) {
        size_t n = strlen(value);
        if (n == 0 || n >= sizeof(t.device_id)) { snprintf(err, err_len, "device_id must be 1-%u characters", (unsigned)sizeof(t.device_id) - 1); return false; }
        memset(t.device_id, 0, sizeof(t.device_id));
        memcpy(t.device_id, value, n);
    } else {
        snprintf(err, err_len, "unknown key");
        return false;
    }

    if (!config_manager_validate(&t, err, err_len)) return false;
    *cfg = t;
    return true;
}
