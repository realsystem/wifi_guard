#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "config_types.h"

bool config_manager_validate(const wg_config_t *cfg, char *err_out, size_t err_len)
{
    size_t len = 0;   // length up to the terminator, or the whole array when there is none
    while (len < sizeof(cfg->device_id) && cfg->device_id[len] != '\0') len++;
    if (len == 0 || len >= sizeof(cfg->device_id)) {
        snprintf(err_out, err_len, "device_id must be 1-%u characters", (unsigned)sizeof(cfg->device_id) - 1);
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = cfg->device_id[i];
        if (!(isalnum((unsigned char)c) || c == '_' || c == '-')) {
            snprintf(err_out, err_len, "device_id must be letters, digits, '_' or '-' only");
            return false;
        }
    }
    if (cfg->mode != WG_MODE_PASSIVE_USB) {
        snprintf(err_out, err_len, "unsupported mode");
        return false;
    }
    if (cfg->heartbeat_seconds < 5 || cfg->heartbeat_seconds > 3600) {
        snprintf(err_out, err_len, "heartbeat_seconds must be 5-3600");
        return false;
    }
    if (cfg->channel_dwell_ms < 100 || cfg->channel_dwell_ms > 10000) {
        snprintf(err_out, err_len, "channel_dwell_ms must be 100-10000");
        return false;
    }
    if (cfg->wifi_enabled && !cfg->wifi_band_24 && !cfg->wifi_band_5) {
        snprintf(err_out, err_len, "wifi enabled but no band selected");
        return false;
    }
    return true;
}
