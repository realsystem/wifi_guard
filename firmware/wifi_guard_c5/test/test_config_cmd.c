// Host tests for the serial configuration commands and the config validation.
#include <stdio.h>
#include <string.h>
#include "config_cmd.h"

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static wg_config_t good(void)
{
    wg_config_t c;
    memset(&c, 0, sizeof(c));
    c.schema_version = WG_CONFIG_SCHEMA_VERSION;
    strcpy(c.device_id, "wifi_guard_c5_test");
    c.mode = WG_MODE_PASSIVE_USB;
    c.heartbeat_seconds = 30;
    c.wifi_enabled = true;
    c.wifi_band_24 = true;
    c.wifi_band_5 = true;
    c.channel_dwell_ms = 2000;
    return c;
}

int main(void)
{
    wg_cmd_t cmd;
    char err[64];

    // --- parsing ---
    CHECK(wg_cmd_parse("GET", &cmd, err, sizeof(err)) && cmd.kind == WG_CMD_GET);
    CHECK(wg_cmd_parse("  get  ", &cmd, err, sizeof(err)) && cmd.kind == WG_CMD_GET);
    CHECK(wg_cmd_parse("save", &cmd, err, sizeof(err)) && cmd.kind == WG_CMD_SAVE);
    CHECK(wg_cmd_parse("Reset", &cmd, err, sizeof(err)) && cmd.kind == WG_CMD_RESET);
    CHECK(wg_cmd_parse("REBOOT", &cmd, err, sizeof(err)) && cmd.kind == WG_CMD_REBOOT);
    CHECK(wg_cmd_parse("SET heartbeat_seconds 60", &cmd, err, sizeof(err)) && cmd.kind == WG_CMD_SET &&
          strcmp(cmd.key, "heartbeat_seconds") == 0 && strcmp(cmd.value, "60") == 0);
    CHECK(wg_cmd_parse("set\tdevice_id\t  my-id  ", &cmd, err, sizeof(err)) && strcmp(cmd.value, "my-id") == 0);
    CHECK(!wg_cmd_parse("", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("   ", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("SET", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("SET heartbeat_seconds", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("GET extra", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("SAVE now", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("FORMAT", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("GETX", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("SET this_key_is_much_too_long_to_fit 1", &cmd, err, sizeof(err)));
    CHECK(!wg_cmd_parse("SET device_id 0123456789012345678901234567890123456789", &cmd, err, sizeof(err)));
    CHECK(wg_cmd_parse("SET device_id a b", &cmd, err, sizeof(err)) && strcmp(cmd.value, "a b") == 0);  // rejected later by validation

    // --- setting values ---
    wg_config_t c = good();
    CHECK(wg_cfg_set(&c, "heartbeat_seconds", "120", err, sizeof(err)) && c.heartbeat_seconds == 120);
    CHECK(wg_cfg_set(&c, "channel_dwell_ms", "500", err, sizeof(err)) && c.channel_dwell_ms == 500);
    CHECK(wg_cfg_set(&c, "wifi_band_5", "off", err, sizeof(err)) && !c.wifi_band_5 && c.wifi_band_24);
    CHECK(wg_cfg_set(&c, "wifi_band_5", "TRUE", err, sizeof(err)) && c.wifi_band_5);
    CHECK(wg_cfg_set(&c, "wifi_enabled", "0", err, sizeof(err)) && !c.wifi_enabled);
    CHECK(wg_cfg_set(&c, "wifi_enabled", "1", err, sizeof(err)) && c.wifi_enabled);
    CHECK(wg_cfg_set(&c, "device_id", "garage-sensor_2", err, sizeof(err)) && strcmp(c.device_id, "garage-sensor_2") == 0);

    // rejected values leave the config unchanged
    wg_config_t before = c;
    CHECK(!wg_cfg_set(&c, "heartbeat_seconds", "4", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "heartbeat_seconds", "3601", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "heartbeat_seconds", "-5", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "heartbeat_seconds", "12abc", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "heartbeat_seconds", "99999999999999999999", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "channel_dwell_ms", "99", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "channel_dwell_ms", "10001", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "wifi_enabled", "maybe", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "device_id", "bad id", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "device_id", "bad\"id", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "device_id", "", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "mode", "active", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "transmit", "true", err, sizeof(err)));
    CHECK(strcmp(err, "unknown key") == 0);
    CHECK(memcmp(&c, &before, sizeof(c)) == 0);

    // no band at all is rejected, in either order of switching off
    c = good();
    CHECK(wg_cfg_set(&c, "wifi_band_24", "false", err, sizeof(err)));
    CHECK(!wg_cfg_set(&c, "wifi_band_5", "false", err, sizeof(err)));
    CHECK(c.wifi_band_5);
    // moving to one band only works in the safe order
    CHECK(wg_cfg_set(&c, "wifi_band_24", "true", err, sizeof(err)));
    CHECK(wg_cfg_set(&c, "wifi_band_5", "false", err, sizeof(err)));

    // validation of a stored/foreign config
    c = good();
    CHECK(config_manager_validate(&c, err, sizeof(err)));
    c.mode = (wg_mode_t)7;
    CHECK(!config_manager_validate(&c, err, sizeof(err)));
    c = good();
    memset(c.device_id, 'a', sizeof(c.device_id));   // no terminator
    CHECK(!config_manager_validate(&c, err, sizeof(err)));
    c = good();
    c.wifi_enabled = false;
    c.wifi_band_24 = c.wifi_band_5 = false;           // Wi-Fi off: no band needed
    CHECK(config_manager_validate(&c, err, sizeof(err)));

    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
