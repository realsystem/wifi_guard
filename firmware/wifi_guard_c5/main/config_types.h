#pragma once
// The configuration struct and its validation: plain C with no ESP-IDF dependency, so the host tests can build it.
// Persistence (NVS) is in config_manager.c; the serial command parser is in config_cmd.c.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WG_CONFIG_SCHEMA_VERSION 2
#define WG_DEVICE_ID_MAX_LEN 32

typedef enum {
    WG_MODE_PASSIVE_USB = 0, // the only mode: USB-only, receive-only
} wg_mode_t;

typedef struct {
    uint32_t schema_version;
    char device_id[WG_DEVICE_ID_MAX_LEN];
    wg_mode_t mode;
    uint32_t heartbeat_seconds;
    // Wi-Fi monitoring (receive-only). Channel lists are fixed in channel_scheduler.c: 2.4 GHz 1/6/11 and
    // the non-DFS 5 GHz channels allowed in the US; only the bands and the dwell time are configurable.
    bool wifi_enabled;
    bool wifi_band_24;
    bool wifi_band_5;
    uint32_t channel_dwell_ms;
} wg_config_t;

// Validates field values (device_id length/charset, ranges, known mode, at least one band).
// Returns true and leaves err_out untouched on success; otherwise false and a short printable reason.
bool config_manager_validate(const wg_config_t *cfg, char *err_out, size_t err_len);
