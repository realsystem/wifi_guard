// Wi-Fi Guard C5 — Phase 1 (foundation).
//
// Scope, deliberately: boot, load/validate configuration, bring up the USB-serial JSON
// transport, and start health telemetry. No radio code exists yet (Phase 2 adds Wi-Fi
// promiscuous capture; Phase 5 adds BLE). This firmware cannot transmit on any radio: it does
// not call esp_wifi_init(), any BLE controller API, or any 802.15.4 API at all.
//
// Acceptance for this phase (per the design doc): a working ESP32-C5 that boots and reports
// diagnostic JSON over USB.

#include "esp_log.h"
#include "nvs_flash.h"

#include "config_manager.h"
#include "health_monitor.h"
#include "transport_usb.h"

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
}
