#pragma once
// Turns captured frames into inventory updates and USB messages. Runs in the Wi-Fi processing task
// (channel_scheduler), never in the radio callback. Phase 4 detectors (rogue AP, deauth, clients) hook in here.

#include <stdint.h>
#include "cJSON.h"
#include "wifi_monitor.h"

typedef struct {
    uint32_t parsed_ok;
    uint32_t parse_too_short;
    uint32_t parse_not_mgmt;
    uint32_t parse_bad_version;
    uint32_t parse_truncated;
    uint32_t beacons;
    uint32_t probe_responses;
    uint32_t probe_requests;
    uint32_t assoc_requests;      // association + reassociation
    uint32_t deauth;
    uint32_t disassoc;
    uint32_t other_mgmt;
} wg_pipeline_stats_t;

void wifi_pipeline_handle(const wg_rx_item_t *item);

// One "inventory" line per AP, then an end marker line. Call between channel dwells, not from a callback.
void wifi_pipeline_report_inventory(void);

// One "wifi.deauth.summary" event per (sender, receiver, kind) heard since the last call, then clears the
// counts. Called once per hop cycle: a flood costs a handful of lines, not one per frame.
void wifi_pipeline_report_deauth(void);

void wifi_pipeline_get_stats(wg_pipeline_stats_t *out);

// {"frames_seen":..,"queue_dropped":..,"aps":..,...} for the heartbeat. Caller owns the result.
cJSON *wifi_pipeline_stats_json(void);
