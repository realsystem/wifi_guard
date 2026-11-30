#pragma once
// Receive-only Wi-Fi capture. Starts the Wi-Fi driver in "null" mode (no station, no access point),
// turns on promiscuous reception of MANAGEMENT frames only, and hands a bounded copy of each frame to a
// queue. Nothing in this module transmits: it never connects, scans actively, or sends any frame
// (tools/check_passive.py fails the build checks if a transmit API appears in the sources).
//
// The receive callback runs in the Wi-Fi task: it only copies and enqueues, never blocks (Section 12).

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// Bytes of each frame kept. Longer frames are cut (flagged in the item); the parser handles cut copies.
#define WG_RX_SNAP_LEN 448
#define WG_RX_QUEUE_LEN 16

typedef struct {
    uint16_t len;        // bytes stored in data[]
    uint16_t orig_len;   // frame length without the FCS, as received
    int8_t rssi;
    uint8_t channel;     // the channel the radio was set to when the frame was queued
    uint8_t data[WG_RX_SNAP_LEN];
} wg_rx_item_t;

typedef struct {
    uint32_t seen;                 // management frames delivered by the driver
    uint32_t queued;
    uint32_t dropped_queue_full;   // callback could not enqueue (consumer too slow)
    uint32_t dropped_bad;          // too short or flagged bad by the driver
    uint32_t cut_off;              // frames longer than WG_RX_SNAP_LEN
} wg_wifi_stats_t;

// band_24 / band_5 select the driver's band mode. Country is set to US (regulatory limits for both bands).
esp_err_t wifi_monitor_start(bool band_24, bool band_5);

esp_err_t wifi_monitor_set_channel(uint8_t channel);
uint8_t wifi_monitor_channel(void);

// Waits up to wait_ms for one frame. Returns false on timeout.
bool wifi_monitor_pop(wg_rx_item_t *item, uint32_t wait_ms);

void wifi_monitor_get_stats(wg_wifi_stats_t *out);
