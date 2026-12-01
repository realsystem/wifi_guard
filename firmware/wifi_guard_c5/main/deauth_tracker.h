#pragma once
// Counts deauthentication / disassociation frames per (sender, receiver, kind) between two reports, so a
// flood becomes a few summary lines instead of one USB message per frame. Pure C, fixed size, no dynamic
// allocation. Not thread-safe: only the Wi-Fi processing task uses it.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WG_DEAUTH_MAX 16

typedef struct {
    bool in_use;
    bool disassoc;          // false = deauthentication
    bool protected_frame;   // 802.11w protected (a forged unprotected frame will not carry it)
    uint8_t src[6];
    uint8_t dst[6];
    uint8_t bssid[6];
    uint16_t reason;        // reason code of the last frame
    uint8_t channel;        // channel of the last frame
    uint32_t count;
} wg_deauth_entry_t;

// Records one frame. Returns false when the table is full and the frame only went into the overflow counter.
bool wg_deauth_record(const uint8_t src[6], const uint8_t dst[6], const uint8_t bssid[6], bool disassoc,
                      bool protected_frame, uint16_t reason, uint8_t channel);

// Copies up to `max` used entries to `out`, returns how many; *overflow gets the frames that did not fit.
// Always clears the table and the overflow counter (a report is a drain).
size_t wg_deauth_drain(wg_deauth_entry_t *out, size_t max, uint32_t *overflow);
