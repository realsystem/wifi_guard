#include "wifi_pipeline.h"

#include <string.h>
#include "ap_inventory.h"
#include "deauth_tracker.h"
#include "esp_timer.h"
#include "frame_parser.h"
#include "transport_usb.h"

static wg_pipeline_stats_t s_stats;

static uint32_t now_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000LL);
}

static void add_ap_fields(cJSON *obj, const wg_ap_t *ap)
{
    char mac[18];
    char ssid[4 * WG_SSID_MAX + 1];
    wg_format_mac(ap->bssid, mac);
    wg_sanitize_ssid((const uint8_t *)ap->ssid, ap->ssid_len, ssid, sizeof(ssid));
    cJSON_AddStringToObject(obj, "ssid", ap->ssid_known ? ssid : "");
    cJSON_AddBoolToObject(obj, "ssid_hidden", !ap->ssid_known);
    cJSON_AddStringToObject(obj, "bssid", mac);
    cJSON_AddNumberToObject(obj, "channel", ap->channel);
    cJSON_AddStringToObject(obj, "band", wg_band_name(ap->channel));
    cJSON_AddNumberToObject(obj, "rssi", ap->rssi_last);
    cJSON_AddStringToObject(obj, "security", wg_security_name(ap->security));
    cJSON_AddBoolToObject(obj, "pmf_required", ap->pmf_required);
}

static void send_ap_event(const char *event, const wg_ap_t *ap, uint8_t changes)
{
    cJSON *obj = transport_usb_envelope("event");
    cJSON_AddStringToObject(obj, "event", event);
    add_ap_fields(obj, ap);
    if (changes) {
        cJSON *list = cJSON_AddArrayToObject(obj, "changed");
        if (changes & WG_AP_CHG_SSID) cJSON_AddItemToArray(list, cJSON_CreateString("ssid"));
        if (changes & WG_AP_CHG_SECURITY) cJSON_AddItemToArray(list, cJSON_CreateString("security"));
        if (changes & WG_AP_CHG_CHANNEL) cJSON_AddItemToArray(list, cJSON_CreateString("channel"));
    }
    cJSON_AddNumberToObject(obj, "first_seen_uptime_s", ap->first_seen_s);
    transport_usb_send(obj);
}

void wifi_pipeline_handle(const wg_rx_item_t *item)
{
    wg_frame_t f;
    bool cut_off = item->len < item->orig_len;
    wg_parse_status_t st = wg_parse_frame_ex(item->data, item->len, cut_off, &f);
    switch (st) {
        case WG_PARSE_OK: break;
        case WG_PARSE_TOO_SHORT: s_stats.parse_too_short++; return;
        case WG_PARSE_NOT_MGMT: s_stats.parse_not_mgmt++; return;
        case WG_PARSE_BAD_VERSION: s_stats.parse_bad_version++; return;
        case WG_PARSE_TRUNCATED: s_stats.parse_truncated++; return;
    }
    s_stats.parsed_ok++;

    switch (f.kind) {
        case WG_FRAME_BEACON:
        case WG_FRAME_PROBE_RESPONSE: {
            if (f.kind == WG_FRAME_BEACON) s_stats.beacons++;
            else s_stats.probe_responses++;
            // The AP's own channel (from the frame) wins over the channel the radio was on.
            uint8_t channel = f.channel_in_frame ? f.channel_in_frame : item->channel;
            const wg_ap_t *ap = NULL;
            uint8_t changes = 0;
            wg_ap_result_t r = ap_inventory_update(&f, channel, item->rssi, now_s(), &ap, &changes);
            if (r == WG_AP_NEW) send_ap_event("wifi.ap.observed", ap, 0);
            else if (r == WG_AP_CHANGED) send_ap_event("wifi.ap.changed", ap, changes);
            break;
        }
        case WG_FRAME_PROBE_REQUEST: s_stats.probe_requests++; break;
        case WG_FRAME_ASSOC_REQUEST:
        case WG_FRAME_REASSOC_REQUEST: s_stats.assoc_requests++; break;
        case WG_FRAME_DEAUTH:
        case WG_FRAME_DISASSOC: {
            bool dis = (f.kind == WG_FRAME_DISASSOC);
            if (dis) s_stats.disassoc++;
            else s_stats.deauth++;
            wg_deauth_record(f.src, f.dst, f.bssid, dis, f.protected_frame, f.reason_code, item->channel);
            break;
        }
        default: s_stats.other_mgmt++; break;
    }
}

void wifi_pipeline_report_inventory(void)
{
    uint32_t t = now_s();
    size_t n = 0;
    for (size_t i = 0; i < WG_AP_MAX; i++) {
        const wg_ap_t *ap = ap_inventory_at(i);
        if (ap == NULL) continue;
        n++;
        cJSON *obj = transport_usb_envelope("inventory");
        cJSON_AddStringToObject(obj, "inventory", "ap");
        add_ap_fields(obj, ap);
        cJSON_AddNumberToObject(obj, "rssi_best", ap->rssi_best);
        cJSON_AddNumberToObject(obj, "observations", ap->count);
        cJSON_AddNumberToObject(obj, "first_seen_uptime_s", ap->first_seen_s);
        cJSON_AddNumberToObject(obj, "last_seen_age_s", t - ap->last_seen_s);
        transport_usb_send(obj);
    }
    cJSON *end = transport_usb_envelope("inventory");
    cJSON_AddStringToObject(end, "inventory", "ap_end");
    cJSON_AddNumberToObject(end, "ap_count", (double)n);
    cJSON_AddNumberToObject(end, "evictions", ap_inventory_evictions());
    transport_usb_send(end);
}

void wifi_pipeline_report_deauth(void)
{
    wg_deauth_entry_t e[WG_DEAUTH_MAX];
    uint32_t overflow = 0;
    size_t n = wg_deauth_drain(e, WG_DEAUTH_MAX, &overflow);
    for (size_t i = 0; i < n; i++) {
        char mac[18];
        cJSON *obj = transport_usb_envelope("event");
        cJSON_AddStringToObject(obj, "event", "wifi.deauth.summary");
        cJSON_AddStringToObject(obj, "frame", e[i].disassoc ? "disassoc" : "deauth");
        wg_format_mac(e[i].src, mac);
        cJSON_AddStringToObject(obj, "src", mac);
        wg_format_mac(e[i].dst, mac);
        cJSON_AddStringToObject(obj, "dst", mac);
        wg_format_mac(e[i].bssid, mac);
        cJSON_AddStringToObject(obj, "bssid", mac);
        cJSON_AddNumberToObject(obj, "count", e[i].count);
        cJSON_AddNumberToObject(obj, "reason", e[i].reason);
        cJSON_AddNumberToObject(obj, "channel", e[i].channel);
        cJSON_AddBoolToObject(obj, "protected", e[i].protected_frame);
        transport_usb_send(obj);
    }
    if (overflow > 0) {
        cJSON *obj = transport_usb_envelope("event");
        cJSON_AddStringToObject(obj, "event", "wifi.deauth.overflow");
        cJSON_AddNumberToObject(obj, "count", overflow);
        transport_usb_send(obj);
    }
}

void wifi_pipeline_get_stats(wg_pipeline_stats_t *out)
{
    *out = s_stats;
}

cJSON *wifi_pipeline_stats_json(void)
{
    wg_wifi_stats_t w;
    wifi_monitor_get_stats(&w);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "frames_seen", w.seen);
    cJSON_AddNumberToObject(o, "frames_queued", w.queued);
    cJSON_AddNumberToObject(o, "dropped_queue_full", w.dropped_queue_full);
    cJSON_AddNumberToObject(o, "dropped_bad", w.dropped_bad);
    cJSON_AddNumberToObject(o, "cut_off", w.cut_off);
    cJSON_AddNumberToObject(o, "parsed_ok", s_stats.parsed_ok);
    cJSON_AddNumberToObject(o, "parse_errors", (double)s_stats.parse_too_short + s_stats.parse_not_mgmt +
                                                   s_stats.parse_bad_version + s_stats.parse_truncated);
    cJSON_AddNumberToObject(o, "beacons", s_stats.beacons);
    cJSON_AddNumberToObject(o, "probe_responses", s_stats.probe_responses);
    cJSON_AddNumberToObject(o, "deauth", s_stats.deauth);
    cJSON_AddNumberToObject(o, "aps", (double)ap_inventory_count());
    return o;
}
