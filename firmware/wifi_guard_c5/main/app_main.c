// Wi-Fi Guard C5 — Phase 2 (Wi-Fi inventory).
//
// Boot, load/validate configuration, bring up the USB-serial JSON transport, start health telemetry,
// then (if enabled) receive-only Wi-Fi management-frame capture with channel hopping and an AP
// inventory. Phase 5 adds BLE. This firmware never transmits on any radio: the Wi-Fi driver runs in
// "null" mode with promiscuous reception only, and tools/check_passive.py rejects transmit APIs.

#include "esp_log.h"
#include "nvs_flash.h"

#include "channel_scheduler.h"
#include "config_manager.h"
#include "health_monitor.h"
#include "serial_commands.h"
#include "transport_usb.h"
#include "wifi_monitor.h"

static const char *TAG = "app_main";

// Lives for the process lifetime; health_monitor's heartbeat task reads cfg.heartbeat_seconds
// from this each cycle, so a future config_manager_save() takes effect without a restart.
static wg_config_t s_config;

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition needs erase (%s); erasing and retrying", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    err = config_manager_init(&s_config);
    if (err != ESP_OK) {
        // config_manager_init() already falls back to defaults internally on any load problem;
        // reaching here means even saving those defaults failed (e.g. NVS partition full/bad).
        // Keep running on in-memory defaults rather than refuse to boot a diagnostic sensor.
        ESP_LOGE(TAG, "config_manager_init degraded (%s); continuing with in-memory defaults",
                 esp_err_to_name(err));
    }

    transport_usb_init(&s_config);
    ESP_LOGI(TAG, "device_id=%s heartbeat_seconds=%u", s_config.device_id, s_config.heartbeat_seconds);

    health_monitor_start(&s_config);
    serial_commands_start(&s_config);

    if (s_config.wifi_enabled) {
        // Receive-only: wifi_monitor never connects, scans actively or transmits (see wifi_monitor.h).
        err = wifi_monitor_start(s_config.wifi_band_24, s_config.wifi_band_5);
        if (err == ESP_OK) {
            channel_scheduler_start(&s_config);
        } else {
            // A radio start-up failure must be visible to the receiver, not silent: report it and keep
            // the heartbeat running so the host sees "alive but not monitoring".
            ESP_LOGE(TAG, "Wi-Fi monitor failed to start: %s", esp_err_to_name(err));
            cJSON *obj = transport_usb_envelope("status");
            cJSON_AddStringToObject(obj, "status", "error");
            cJSON_AddStringToObject(obj, "error", "wifi_start_failed");
            cJSON_AddStringToObject(obj, "detail", esp_err_to_name(err));
            transport_usb_send(obj);
        }
    }
}
