#pragma once
// Fixed-size table of observed access points, keyed by BSSID. No dynamic allocation. Not thread-safe:
// only the Wi-Fi processing task touches it. When full, the least recently seen entry is replaced
// (and counted), so a flood of fake BSSIDs cannot grow memory.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "frame_parser.h"

#define WG_AP_MAX 256  // 96 filled up within minutes in a dense neighbourhood (264 evictions in 82 min)

typedef struct {
    bool in_use;
    uint8_t bssid[6];
    char ssid[WG_SSID_MAX + 1];
    uint8_t ssid_len;
    bool ssid_known;        // false while only hidden-SSID beacons were seen
    uint8_t channel;
    wg_security_t security;
    bool pmf_capable;
    bool pmf_required;
    int8_t rssi_last;
    int8_t rssi_best;
    uint32_t first_seen_s;  // seconds since boot
    uint32_t last_seen_s;
    uint32_t count;
} wg_ap_t;

typedef enum {
    WG_AP_UNCHANGED = 0,
    WG_AP_NEW,
    WG_AP_CHANGED,
} wg_ap_result_t;

// What changed on an existing AP (bit flags, valid with WG_AP_CHANGED).
#define WG_AP_CHG_SSID 0x01
#define WG_AP_CHG_SECURITY 0x02
#define WG_AP_CHG_CHANNEL 0x04

// Records a beacon or probe response. `channel` is the best channel known for the AP (from the frame or
// from the radio). Returns what happened; *ap_out points at the entry; *changes gets WG_AP_CHG_* flags.
wg_ap_result_t ap_inventory_update(const wg_frame_t *frame, uint8_t channel, int8_t rssi, uint32_t now_s,
                                   const wg_ap_t **ap_out, uint8_t *changes);

size_t ap_inventory_count(void);
const wg_ap_t *ap_inventory_at(size_t index);  // index over 0..WG_AP_MAX-1, NULL for an unused slot
uint32_t ap_inventory_evictions(void);
