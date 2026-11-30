#include "config_manager.h"

#include <ctype.h>
#include <string.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "config_manager";
static const char *NVS_NAMESPACE = "wg_cfg";
static const char *NVS_KEY_BLOB = "cfg_v2"; // name ties the key to the schema version on purpose

void config_manager_defaults(wg_config_t *out)
{
    memset(out, 0, sizeof(*out));
    out->schema_version = WG_CONFIG_SCHEMA_VERSION;

    uint8_t mac[6] = {0};
    // ESP_MAC_WIFI_STA reads the factory base MAC even before Wi-Fi is initialized (Phase 1
    // has no radio running yet); this keeps device_id stable and unique per board without
    // needing the radio stack up just to name the device.
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        snprintf(out->device_id, sizeof(out->device_id), "wifi_guard_c5_%02x%02x", mac[4], mac[5]);
    } else {
        snprintf(out->device_id, sizeof(out->device_id), "wifi_guard_c5_unknown");
    }

    out->mode = WG_MODE_PASSIVE_USB;
    out->heartbeat_seconds = 30;
    out->wifi_enabled = true;
    out->wifi_band_24 = true;
    out->wifi_band_5 = true;
    out->channel_dwell_ms = 2000;  // initial test value from the design, not a tuned optimum
}

bool config_manager_validate(const wg_config_t *cfg, char *err_out, size_t err_len)
{
    size_t len = strnlen(cfg->device_id, sizeof(cfg->device_id));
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

esp_err_t config_manager_save(const wg_config_t *cfg)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open for save failed: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_set_blob(handle, NVS_KEY_BLOB, cfg, sizeof(*cfg));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving config failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t config_manager_reset(wg_config_t *out)
{
    config_manager_defaults(out);
    return config_manager_save(out);
}

esp_err_t config_manager_init(wg_config_t *out)
{
    wg_config_t loaded;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open failed (%s); using defaults", esp_err_to_name(err));
        config_manager_defaults(out);
        return config_manager_save(out);
    }

    size_t required_size = sizeof(loaded);
    err = nvs_get_blob(handle, NVS_KEY_BLOB, &loaded, &required_size);
    nvs_close(handle);

    // A short/garbled read, a size mismatch after a struct change, or a version this firmware
    // does not recognize is never half-trusted: fall straight back to built-in defaults and
    // save them, rather than risk running with a partially-overlaid or foreign configuration.
    if (err != ESP_OK || required_size != sizeof(loaded) || loaded.schema_version != WG_CONFIG_SCHEMA_VERSION) {
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGI(TAG, "no saved config; writing defaults");
        } else {
            ESP_LOGW(TAG, "saved config unusable (err=%s size=%u version=%u); resetting to defaults",
                     esp_err_to_name(err), (unsigned)required_size, loaded.schema_version);
        }
        config_manager_defaults(out);
        return config_manager_save(out);
    }

    char err_msg[64];
    if (!config_manager_validate(&loaded, err_msg, sizeof(err_msg))) {
        ESP_LOGW(TAG, "saved config failed validation (%s); resetting to defaults", err_msg);
        config_manager_defaults(out);
        return config_manager_save(out);
    }

    *out = loaded;
    return ESP_OK;
}

cJSON *config_manager_to_json(const wg_config_t *cfg)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "schema_version", cfg->schema_version);
    cJSON_AddStringToObject(obj, "device_id", cfg->device_id);
    cJSON_AddStringToObject(obj, "mode", cfg->mode == WG_MODE_PASSIVE_USB ? "passive_usb" : "unknown");
    cJSON_AddNumberToObject(obj, "heartbeat_seconds", cfg->heartbeat_seconds);
    cJSON *wifi = cJSON_AddObjectToObject(obj, "wifi");
    cJSON_AddBoolToObject(wifi, "enabled", cfg->wifi_enabled);
    cJSON *bands = cJSON_AddArrayToObject(wifi, "bands");
    if (cfg->wifi_band_24) cJSON_AddItemToArray(bands, cJSON_CreateString("2.4GHz"));
    if (cfg->wifi_band_5) cJSON_AddItemToArray(bands, cJSON_CreateString("5GHz"));
    cJSON_AddNumberToObject(wifi, "channel_dwell_ms", cfg->channel_dwell_ms);
    return obj;
}
