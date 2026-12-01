#include "serial_commands.h"

#include <string.h>
#include "config_cmd.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "transport_usb.h"

static const char *TAG = "serial_commands";

#define LINE_MAX_LEN 120

static const wg_config_t *s_active;
static wg_config_t s_pending;
static bool s_saved_differs;   // pending was saved to flash and differs from what is running

static void respond(const char *command, bool ok, const char *error, bool show_config)
{
    cJSON *obj = transport_usb_envelope("config_response");
    cJSON_AddStringToObject(obj, "command", command);
    cJSON_AddBoolToObject(obj, "ok", ok);
    if (error) cJSON_AddStringToObject(obj, "error", error);
    if (show_config) {
        cJSON_AddItemToObject(obj, "active", config_manager_to_json(s_active));
        cJSON_AddItemToObject(obj, "pending", config_manager_to_json(&s_pending));
    }
    cJSON_AddBoolToObject(obj, "restart_required", memcmp(&s_pending, s_active, sizeof(s_pending)) != 0 && s_saved_differs);
    cJSON_AddBoolToObject(obj, "unsaved_changes", memcmp(&s_pending, s_active, sizeof(s_pending)) != 0 && !s_saved_differs);
    transport_usb_send(obj);
}

static void handle_line(const char *line)
{
    wg_cmd_t cmd;
    char err[64];
    if (!wg_cmd_parse(line, &cmd, err, sizeof(err))) {
        respond("invalid", false, err, false);
        return;
    }
    switch (cmd.kind) {
        case WG_CMD_GET:
            respond("get", true, NULL, true);
            break;
        case WG_CMD_SET:
            if (wg_cfg_set(&s_pending, cmd.key, cmd.value, err, sizeof(err))) {
                s_saved_differs = false;   // edited again since the last save
                respond("set", true, NULL, true);
            } else {
                respond("set", false, err, false);
            }
            break;
        case WG_CMD_SAVE:
            if (!config_manager_validate(&s_pending, err, sizeof(err))) {
                respond("save", false, err, false);
            } else if (config_manager_save(&s_pending) != ESP_OK) {
                respond("save", false, "could not write the configuration to flash", false);
            } else {
                s_saved_differs = true;
                respond("save", true, NULL, true);
            }
            break;
        case WG_CMD_RESET:
            if (config_manager_reset(&s_pending) != ESP_OK) {
                respond("reset", false, "could not write the defaults to flash", false);
            } else {
                s_saved_differs = true;
                respond("reset", true, NULL, true);
            }
            break;
        case WG_CMD_REBOOT:
            respond("reboot", true, NULL, false);
            vTaskDelay(pdMS_TO_TICKS(500));   // let the answer leave the port
            esp_restart();
            break;
    }
}

static void commands_task(void *arg)
{
    (void)arg;
    char line[LINE_MAX_LEN + 1];
    size_t n = 0;
    bool overflow = false;
    uint8_t buf[32];
    for (;;) {
        int got = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(200));
        for (int i = 0; i < got; i++) {
            uint8_t c = buf[i];
            if (c == '\r' || c == '\n') {
                if (overflow) {
                    respond("invalid", false, "line too long", false);
                } else if (n > 0) {
                    line[n] = '\0';
                    handle_line(line);
                }
                n = 0;
                overflow = false;
            } else if (c >= 0x20 && c < 0x7f) {
                if (n < LINE_MAX_LEN) line[n++] = (char)c;
                else overflow = true;
            }
        }
    }
}

void serial_commands_start(const wg_config_t *active)
{
    s_active = active;
    s_pending = *active;
    s_saved_differs = false;
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "USB serial driver install failed: configuration commands are unavailable");
        return;
    }
    if (xTaskCreate(commands_task, "wg_cmd", 4096, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        ESP_LOGE(TAG, "failed to create the command task");
    }
}
