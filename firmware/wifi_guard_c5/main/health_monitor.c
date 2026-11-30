#include "health_monitor.h"

#include <inttypes.h>
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "transport_usb.h"

static const char *TAG = "health_monitor";
#define BOOT_MESSAGE_DELAY_S 3

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
        case ESP_RST_POWERON: return "poweron";
        case ESP_RST_EXT: return "external_pin";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt_watchdog";
        case ESP_RST_TASK_WDT: return "task_watchdog";
        case ESP_RST_WDT: return "other_watchdog";
        case ESP_RST_DEEPSLEEP: return "deepsleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO: return "sdio";
        case ESP_RST_USB: return "usb";
        case ESP_RST_JTAG: return "jtag";
        case ESP_RST_EFUSE: return "efuse_error";
        case ESP_RST_PWR_GLITCH: return "power_glitch";
        case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
        default: return "unknown";
    }
}

static void send_boot_message(void)
{
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    const esp_app_desc_t *app = esp_app_get_description();

    cJSON *obj = transport_usb_envelope("status");
    cJSON_AddStringToObject(obj, "status", "boot");
    cJSON_AddStringToObject(obj, "chip_model", "esp32c5"); // only target this firmware builds for (Phase 1)
    // esp_chip_info revision is major*100 + minor (100 = v1.0); report it readable.
    char rev_str[8];
    snprintf(rev_str, sizeof(rev_str), "v%u.%u", chip_info.revision / 100, chip_info.revision % 100);
    cJSON_AddStringToObject(obj, "chip_revision", rev_str);
    cJSON_AddNumberToObject(obj, "cores", chip_info.cores);
    cJSON_AddStringToObject(obj, "idf_version", esp_get_idf_version());
    cJSON_AddStringToObject(obj, "firmware_version", app->version);
    cJSON_AddStringToObject(obj, "mac", mac_str);
    cJSON_AddStringToObject(obj, "reset_reason", reset_reason_name(esp_reset_reason()));
    transport_usb_send(obj);
}

static void heartbeat_task(void *arg)
{
    const wg_config_t *cfg = (const wg_config_t *)arg; // app_main keeps cfg alive for the process lifetime
    esp_task_wdt_add(NULL);

    // The USB-Serial/JTAG port drops and re-enumerates on every reset, so a host that opens the
    // port after the reset would miss a boot message sent at the instant of startup. Wait a few
    // seconds (well under the 10 s TWDT timeout) so a receiver that reconnects promptly sees it.
    for (int i = 0; i < BOOT_MESSAGE_DELAY_S; i++) {
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    send_boot_message();

    uint32_t min_free_heap_ever = UINT32_MAX;
    for (;;) {
        uint32_t free_heap = esp_get_free_heap_size();
        uint32_t min_free_heap = esp_get_minimum_free_heap_size();
        if (min_free_heap < min_free_heap_ever) {
            min_free_heap_ever = min_free_heap;
        }

        cJSON *obj = transport_usb_envelope("telemetry");
        cJSON_AddStringToObject(obj, "status", "heartbeat");
        cJSON_AddNumberToObject(obj, "uptime_s", (double)(esp_timer_get_time() / 1000000LL));
        cJSON_AddNumberToObject(obj, "free_heap_bytes", free_heap);
        cJSON_AddNumberToObject(obj, "min_free_heap_bytes", min_free_heap);
        cJSON_AddNumberToObject(obj, "task_count", uxTaskGetNumberOfTasks());
        // Radio/frame counters (frames_seen, frames_dropped, scan coverage) are added once
        // Phase 2's channel scheduler and frame_parser exist; omitted here rather than faked.
        transport_usb_send(obj);

        // Reset the watchdog every second instead of once per heartbeat_seconds: the TWDT
        // timeout (sdkconfig.defaults: 10 s) is independent of, and shorter than, the maximum
        // configurable heartbeat_seconds (3600 s per config_manager_validate()), so a single
        // reset-then-sleep-for-heartbeat_seconds would itself trip the watchdog. Chunking keeps
        // the watchdog meaningful (a loop that is actually stuck still gets caught quickly).
        for (uint32_t waited_s = 0; waited_s < cfg->heartbeat_seconds; waited_s++) {
            esp_task_wdt_reset();
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
}

void health_monitor_start(const wg_config_t *cfg)
{
    BaseType_t ok = xTaskCreate(heartbeat_task, "wg_heartbeat", 4096, (void *)cfg, tskIDLE_PRIORITY + 1, NULL);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "failed to create heartbeat task");
    }
}
