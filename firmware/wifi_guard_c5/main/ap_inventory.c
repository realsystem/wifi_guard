#include "ap_inventory.h"

#include <string.h>

static wg_ap_t s_aps[WG_AP_MAX];
static uint32_t s_evictions;

static wg_ap_t *find(const uint8_t *bssid)
{
    for (size_t i = 0; i < WG_AP_MAX; i++) {
        if (s_aps[i].in_use && memcmp(s_aps[i].bssid, bssid, 6) == 0) return &s_aps[i];
    }
    return NULL;
}

static wg_ap_t *take_slot(void)
{
    wg_ap_t *oldest = NULL;
    for (size_t i = 0; i < WG_AP_MAX; i++) {
        if (!s_aps[i].in_use) return &s_aps[i];
        if (oldest == NULL || s_aps[i].last_seen_s < oldest->last_seen_s) oldest = &s_aps[i];
    }
    s_evictions++;
    memset(oldest, 0, sizeof(*oldest));
    return oldest;
}

wg_ap_result_t ap_inventory_update(const wg_frame_t *f, uint8_t channel, int8_t rssi, uint32_t now_s,
                                   const wg_ap_t **ap_out, uint8_t *changes)
{
    *changes = 0;
    wg_ap_t *ap = find(f->bssid);
    wg_ap_result_t result = WG_AP_UNCHANGED;

    bool has_ssid = f->ssid_present && !f->ssid_hidden;

    if (ap == NULL) {
        ap = take_slot();
        memset(ap, 0, sizeof(*ap));
        ap->in_use = true;
        memcpy(ap->bssid, f->bssid, 6);
        ap->first_seen_s = now_s;
        ap->rssi_best = rssi;
        result = WG_AP_NEW;
        if (has_ssid) {
            memcpy(ap->ssid, f->ssid, f->ssid_len);
            ap->ssid[f->ssid_len] = '\0';
            ap->ssid_len = f->ssid_len;
            ap->ssid_known = true;
        }
        ap->channel = channel;
        ap->security = f->security;
        ap->pmf_capable = f->pmf_capable;
        ap->pmf_required = f->pmf_required;
    } else {
        // A hidden-SSID beacon never erases a name learned from a probe response.
        if (has_ssid && (!ap->ssid_known || ap->ssid_len != f->ssid_len || memcmp(ap->ssid, f->ssid, f->ssid_len) != 0)) {
            if (ap->ssid_known) *changes |= WG_AP_CHG_SSID;
            memcpy(ap->ssid, f->ssid, f->ssid_len);
            ap->ssid[f->ssid_len] = '\0';
            ap->ssid_len = f->ssid_len;
            ap->ssid_known = true;
        }
        // A cut-off frame (security UNKNOWN) never overwrites a known security setting.
        if (f->security != WG_SEC_UNKNOWN && f->security != ap->security) {
            if (ap->security != WG_SEC_UNKNOWN) *changes |= WG_AP_CHG_SECURITY;
            ap->security = f->security;
        }
        if (f->security != WG_SEC_UNKNOWN) {
            ap->pmf_capable = f->pmf_capable;
            ap->pmf_required = f->pmf_required;
        }
        if (channel != 0 && channel != ap->channel) {
            if (ap->channel != 0) *changes |= WG_AP_CHG_CHANNEL;
            ap->channel = channel;
        }
        if (rssi > ap->rssi_best) ap->rssi_best = rssi;
        if (*changes) result = WG_AP_CHANGED;
    }
    ap->rssi_last = rssi;
    ap->last_seen_s = now_s;
    if (ap->count < UINT32_MAX) ap->count++;
    *ap_out = ap;
    return result;
}

size_t ap_inventory_count(void)
{
    size_t n = 0;
    for (size_t i = 0; i < WG_AP_MAX; i++) {
        if (s_aps[i].in_use) n++;
    }
    return n;
}

const wg_ap_t *ap_inventory_at(size_t index)
{
    if (index >= WG_AP_MAX || !s_aps[index].in_use) return NULL;
    return &s_aps[index];
}

uint32_t ap_inventory_evictions(void)
{
    return s_evictions;
}
