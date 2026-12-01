#pragma once
// Serial configuration commands, one per line:
//   GET | SET <key> <value> | SAVE | RESET | REBOOT
// Plain C (no ESP-IDF): parsing and "apply a setting to a config copy" are host-tested.
// Keys: heartbeat_seconds, channel_dwell_ms, wifi_enabled, wifi_band_24, wifi_band_5, device_id.
// Booleans accept true/false/on/off/1/0. Nothing here can enable transmission: there is no such setting.

#include "config_types.h"

typedef enum {
    WG_CMD_GET,
    WG_CMD_SET,
    WG_CMD_SAVE,
    WG_CMD_RESET,
    WG_CMD_REBOOT,
} wg_cmd_kind_t;

typedef struct {
    wg_cmd_kind_t kind;
    char key[24];
    char value[40];
} wg_cmd_t;

// Parses one line (without the line ending). Command words are case-insensitive. Returns false with a
// short reason in err for an empty line, an unknown command, or wrong arguments.
bool wg_cmd_parse(const char *line, wg_cmd_t *out, char *err, size_t err_len);

// Applies key=value to *cfg only if the whole resulting config is valid; otherwise *cfg is unchanged,
// and false + a reason are returned.
bool wg_cfg_set(wg_config_t *cfg, const char *key, const char *value, char *err, size_t err_len);
