#pragma once
// Configuration manager: NVS-backed runtime configuration for Wi-Fi Guard C5.
//
// Phase 1 scope: device identity and reporting cadence only. Radio, detection and MQTT
// settings (Sections 6/7/11 of the design) are added by the phases that implement them;
// this struct and the JSON schema below will grow, but the version field lets a later
// firmware tell an old saved config apart from a new one before trusting it.

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "cJSON.h"

#include "config_types.h"

// Loads configuration from NVS, or writes and returns built-in defaults if none is stored
// yet or the stored schema_version does not match WG_CONFIG_SCHEMA_VERSION (never half-trusts
// an old/foreign blob: unknown or mismatched versions fall back to defaults, which are then
// saved so the device has a known-good config from the next boot on).
esp_err_t config_manager_init(wg_config_t *out);

// Persists the given configuration to NVS. Does not validate; call config_manager_validate()
// first on anything that did not already come from config_manager_init() or a previous save.
esp_err_t config_manager_save(const wg_config_t *cfg);

// Restores built-in defaults, in memory and in NVS.
esp_err_t config_manager_reset(wg_config_t *out);

// Fills in built-in defaults (device_id derived from the station MAC, e.g. "wifi_guard_c5_a1b2").
void config_manager_defaults(wg_config_t *out);

// Serializes cfg as a JSON object the "configuration_response" / "GET configuration" message
// can send as-is (caller owns and must cJSON_Delete() the result).
cJSON *config_manager_to_json(const wg_config_t *cfg);
