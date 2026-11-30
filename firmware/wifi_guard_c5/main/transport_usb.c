#include "transport_usb.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "transport_usb";
static char s_device_id[WG_DEVICE_ID_MAX_LEN];
static SemaphoreHandle_t s_write_mutex;

void transport_usb_init(const wg_config_t *cfg)
{
    strncpy(s_device_id, cfg->device_id, sizeof(s_device_id) - 1);
    s_device_id[sizeof(s_device_id) - 1] = '\0';
    s_write_mutex = xSemaphoreCreateMutex();
    // setvbuf is not strictly required on the USB-Serial/JTAG console driver, but line
    // buffering keeps each JSON line flushed together instead of split mid-line under load.
    setvbuf(stdout, NULL, _IOLBF, 512);
    ESP_LOGI(TAG, "USB-serial JSON transport ready (device_id=%s)", s_device_id);
}

cJSON *transport_usb_envelope(const char *message_type)
{
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "protocol_version", WG_PROTOCOL_VERSION);
    cJSON_AddStringToObject(obj, "device_id", s_device_id);
    cJSON_AddStringToObject(obj, "message_type", message_type);
    // time(NULL) in seconds. Phase 1 has no time source (no network, no RTC chip): the value is
    // whatever the chip's retained RTC clock holds (it counts from the board's last power-up,
    // not from the last reset, and is NOT wall-clock time). Consumers must not treat it as UTC
    // until a later phase adds time sync; the receiver stamps its own receive time for that.
    cJSON_AddNumberToObject(obj, "timestamp", (double)time(NULL));
    return obj;
}

void transport_usb_send(cJSON *obj)
{
    char *text = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    if (text == NULL) {
        ESP_LOGE(TAG, "cJSON_PrintUnformatted failed (out of memory?)");
        return;
    }
    if (xSemaphoreTake(s_write_mutex, pdMS_TO_TICKS(1000)) == pdTRUE) {
        fputs(text, stdout);
        fputc('\n', stdout);
        fflush(stdout);
        xSemaphoreGive(s_write_mutex);
    } else {
        ESP_LOGW(TAG, "write mutex timed out; dropped one message");
    }
    cJSON_free(text);
}
