#include "wifi_monitor.h"

#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

static const char *TAG = "wifi_monitor";

static QueueHandle_t s_queue;
static volatile uint8_t s_channel = 0;
static wg_wifi_stats_t s_stats;  // written by the Wi-Fi task (callback); read by others for diagnostics only

// Runs in the Wi-Fi task. Copy, enqueue, return: no logging, no allocation, no blocking.
static void rx_callback(void *buf, wifi_promiscuous_pkt_type_t type)
{
    if (type != WIFI_PKT_MGMT || buf == NULL) return;
    const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
    s_stats.seen++;

    uint32_t sig_len = pkt->rx_ctrl.sig_len;       // includes the 4-byte FCS
    if (pkt->rx_ctrl.rx_state != 0 || sig_len < 4 + 24) {
        s_stats.dropped_bad++;
        return;
    }
    uint32_t len = sig_len - 4;

    wg_rx_item_t item;
    item.orig_len = (uint16_t)len;
    item.rssi = (int8_t)pkt->rx_ctrl.rssi;
    item.channel = s_channel;
    uint32_t keep = len > WG_RX_SNAP_LEN ? WG_RX_SNAP_LEN : len;
    if (len > WG_RX_SNAP_LEN) s_stats.cut_off++;
    item.len = (uint16_t)keep;
    memcpy(item.data, pkt->payload, keep);

    if (xQueueSend(s_queue, &item, 0) == pdTRUE) {
        s_stats.queued++;
    } else {
        s_stats.dropped_queue_full++;
    }
}

esp_err_t wifi_monitor_start(bool band_24, bool band_5)
{
    if (!band_24 && !band_5) return ESP_ERR_INVALID_ARG;

    s_queue = xQueueCreate(WG_RX_QUEUE_LEN, sizeof(wg_rx_item_t));
    if (s_queue == NULL) return ESP_ERR_NO_MEM;

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) return err;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;  // INVALID_STATE: loop already exists

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) return err;
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_storage(WIFI_STORAGE_RAM));  // never persist Wi-Fi settings
    err = esp_wifi_set_mode(WIFI_MODE_NULL);  // no station, no access point
    if (err != ESP_OK) return err;
    err = esp_wifi_start();
    if (err != ESP_OK) return err;

    err = esp_wifi_set_country_code("US", false);
    if (err != ESP_OK) ESP_LOGW(TAG, "set_country_code failed: %s", esp_err_to_name(err));

    wifi_band_mode_t mode = (band_24 && band_5) ? WIFI_BAND_MODE_AUTO : (band_5 ? WIFI_BAND_MODE_5G_ONLY : WIFI_BAND_MODE_2G_ONLY);
    err = esp_wifi_set_band_mode(mode);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set_band_mode failed: %s", esp_err_to_name(err));
        return err;
    }

    wifi_promiscuous_filter_t filter = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT};
    err = esp_wifi_set_promiscuous_filter(&filter);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_promiscuous_rx_cb(rx_callback);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_promiscuous(true);
    if (err != ESP_OK) return err;

    ESP_LOGI(TAG, "receive-only management-frame capture on (band_24=%d band_5=%d)", band_24, band_5);
    return ESP_OK;
}

esp_err_t wifi_monitor_set_channel(uint8_t channel)
{
    esp_err_t err = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
    if (err == ESP_OK) s_channel = channel;
    return err;
}

uint8_t wifi_monitor_channel(void)
{
    return s_channel;
}

bool wifi_monitor_pop(wg_rx_item_t *item, uint32_t wait_ms)
{
    return xQueueReceive(s_queue, item, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

void wifi_monitor_get_stats(wg_wifi_stats_t *out)
{
    *out = s_stats;
}
