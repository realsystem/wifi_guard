#include "deauth_tracker.h"

#include <string.h>

static wg_deauth_entry_t s_tab[WG_DEAUTH_MAX];
static uint32_t s_overflow;

bool wg_deauth_record(const uint8_t src[6], const uint8_t dst[6], const uint8_t bssid[6], bool disassoc,
                      bool protected_frame, uint16_t reason, uint8_t channel)
{
    wg_deauth_entry_t *free_slot = NULL;
    for (size_t i = 0; i < WG_DEAUTH_MAX; i++) {
        wg_deauth_entry_t *e = &s_tab[i];
        if (!e->in_use) {
            if (free_slot == NULL) free_slot = e;
            continue;
        }
        if (e->disassoc == disassoc && e->protected_frame == protected_frame &&
            memcmp(e->src, src, 6) == 0 && memcmp(e->dst, dst, 6) == 0) {
            e->count++;
            e->reason = reason;
            e->channel = channel;
            return true;
        }
    }
    if (free_slot == NULL) {
        s_overflow++;
        return false;
    }
    free_slot->in_use = true;
    free_slot->disassoc = disassoc;
    free_slot->protected_frame = protected_frame;
    memcpy(free_slot->src, src, 6);
    memcpy(free_slot->dst, dst, 6);
    memcpy(free_slot->bssid, bssid, 6);
    free_slot->reason = reason;
    free_slot->channel = channel;
    free_slot->count = 1;
    return true;
}

size_t wg_deauth_drain(wg_deauth_entry_t *out, size_t max, uint32_t *overflow)
{
    size_t n = 0;
    for (size_t i = 0; i < WG_DEAUTH_MAX; i++) {
        if (!s_tab[i].in_use) continue;
        if (out != NULL && n < max) out[n] = s_tab[i];
        else s_overflow += s_tab[i].count;
        n = (n < max) ? n + 1 : n;
    }
    if (overflow != NULL) *overflow = s_overflow;
    memset(s_tab, 0, sizeof(s_tab));
    s_overflow = 0;
    return n;
}
