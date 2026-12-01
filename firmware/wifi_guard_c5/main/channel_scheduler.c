#include "channel_scheduler.h"

#include <string.h>
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "transport_usb.h"
#include "wifi_monitor.h"
#include "wifi_pipeline.h"

static const char *TAG = "channel_scheduler";

static const uint8_t CH_24[] = {1, 6, 11};
static const uint8_t CH_5[] = {36, 40, 44, 48, 149, 153, 157, 161, 165};
#define MAX_CHANNELS (sizeof(CH_24) + sizeof(CH_5))

#define INVENTORY_INTERVAL_S 60

typedef struct {
    uint8_t channel;
    uint32_t visits;
    uint32_t frames;        // frames received while the radio was on this channel
    uint32_t dwell_ms;      // time actually spent on it (sum over visits)
    uint32_t set_failures;  // the channel could not be selected: a missed window
} chan_stat_t;

static chan_stat_t s_chan[MAX_CHANNELS];
static size_t s_nchan;
static const wg_config_t *s_cfg;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void send_diagnostic(uint32_t cycles, int64_t cycle_ms, uint32_t expected_ms)
{
    cJSON *obj = transport_usb_envelope("diagnostic");
    cJSON_AddStringToObject(obj, "diagnostic", "wifi_coverage");
    cJSON_AddNumberToObject(obj, "cycles", cycles);
    cJSON_AddNumberToObject(obj, "last_cycle_ms", (double)cycle_ms);
    cJSON_AddNumberToObject(obj, "expected_cycle_ms", expected_ms);
    cJSON_AddNumberToObject(obj, "dwell_ms_config", s_cfg->channel_dwell_ms);
    cJSON *list = cJSON_AddArrayToObject(obj, "channels");
    for (size_t i = 0; i < s_nchan; i++) {
        cJSON *c = cJSON_CreateObject();
        cJSON_AddNumberToObject(c, "ch", s_chan[i].channel);
        cJSON_AddNumberToObject(c, "visits", s_chan[i].visits);
        cJSON_AddNumberToObject(c, "frames", s_chan[i].frames);
        cJSON_AddNumberToObject(c, "dwell_ms", s_chan[i].dwell_ms);
        cJSON_AddNumberToObject(c, "set_failures", s_chan[i].set_failures);
        cJSON_AddItemToArray(list, c);
    }
    cJSON_AddItemToObject(obj, "wifi", wifi_pipeline_stats_json());
    transport_usb_send(obj);
}

static void scheduler_task(void *arg)
{
    (void)arg;
    esp_task_wdt_add(NULL);

    uint32_t cycles = 0;
    int64_t last_inventory_ms = now_ms();
    wg_rx_item_t item;  // ~460 bytes on this task's stack

    for (;;) {
        int64_t cycle_start = now_ms();
        for (size_t i = 0; i < s_nchan; i++) {
            chan_stat_t *cs = &s_chan[i];
            esp_task_wdt_reset();
            if (wifi_monitor_set_channel(cs->channel) != ESP_OK) {
                cs->set_failures++;  // a missed observation window, reported in the diagnostic
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            cs->visits++;
            int64_t start = now_ms();
            int64_t deadline = start + s_cfg->channel_dwell_ms;
            for (;;) {
                int64_t left = deadline - now_ms();
                if (left <= 0) break;
                esp_task_wdt_reset();
                uint32_t wait = left > 100 ? 100 : (uint32_t)left;
                if (wifi_monitor_pop(&item, wait)) {
                    cs->frames++;
                    wifi_pipeline_handle(&item);
                }
            }
            cs->dwell_ms += (uint32_t)(now_ms() - start);
        }
        cycles++;
        int64_t cycle_ms = now_ms() - cycle_start;
        wifi_pipeline_report_deauth();
        send_diagnostic(cycles, cycle_ms, (uint32_t)(s_nchan * s_cfg->channel_dwell_ms));

        if (now_ms() - last_inventory_ms >= (int64_t)INVENTORY_INTERVAL_S * 1000) {
            wifi_pipeline_report_inventory();
            last_inventory_ms = now_ms();
        }
    }
}

void channel_scheduler_start(const wg_config_t *cfg)
{
    s_cfg = cfg;
    s_nchan = 0;
    memset(s_chan, 0, sizeof(s_chan));
    if (cfg->wifi_band_24) {
        for (size_t i = 0; i < sizeof(CH_24); i++) s_chan[s_nchan++].channel = CH_24[i];
    }
    if (cfg->wifi_band_5) {
        for (size_t i = 0; i < sizeof(CH_5); i++) s_chan[s_nchan++].channel = CH_5[i];
    }
    ESP_LOGI(TAG, "%u channels, dwell %u ms", (unsigned)s_nchan, (unsigned)cfg->channel_dwell_ms);
    if (xTaskCreate(scheduler_task, "wg_wifi", 6144, NULL, tskIDLE_PRIORITY + 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "failed to create the Wi-Fi task");
    }
}
