#include "frame_parser.h"

#include <stdio.h>
#include <string.h>

#define MGMT_HEADER_LEN 24
#define HT_CONTROL_LEN 4

// Frame control, byte 0: version (bits 0-1), type (bits 2-3), subtype (bits 4-7).
// Frame control, byte 1: bit 6 = protected frame, bit 7 = order (HT control field present in management frames).
#define FC_TYPE_MGMT 0
#define FC_PROTECTED 0x40
#define FC_ORDER 0x80

#define CAP_PRIVACY 0x0010

#define IE_SSID 0
#define IE_DS_PARAMS 3
#define IE_RSN 48
#define IE_HT_OPERATION 61
#define IE_VENDOR 221

#define RSN_CAP_MFPR 0x0040
#define RSN_CAP_MFPC 0x0080

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

// AKM suite selector types (OUI 00-0F-AC): 1 = 802.1X, 2 = PSK, 3 = FT 802.1X, 4 = FT PSK,
// 5 = 802.1X SHA-256, 6 = PSK SHA-256, 8 = SAE, 9 = FT SAE, 18 = OWE.
static void parse_rsn(const uint8_t *ie, size_t len, wg_frame_t *f)
{
    // version(2) group cipher(4) pairwise count(2) pairwise list(4*n) akm count(2) akm list(4*m) caps(2)
    if (len < 8) {
        f->security = WG_SEC_WPA2;  // an RSN element exists but is too short to say more
        return;
    }
    size_t off = 2 + 4;
    uint16_t pairwise = rd16(ie + off);
    off += 2;
    if (pairwise > 16 || off + (size_t)pairwise * 4 + 2 > len) {
        f->security = WG_SEC_WPA2;
        return;
    }
    off += (size_t)pairwise * 4;
    uint16_t akm_count = rd16(ie + off);
    off += 2;
    if (akm_count > 16 || off + (size_t)akm_count * 4 > len) {
        f->security = WG_SEC_WPA2;
        return;
    }
    bool psk = false, sae = false, ent = false, owe = false;
    for (uint16_t i = 0; i < akm_count; i++) {
        const uint8_t *s = ie + off + (size_t)i * 4;
        if (s[0] == 0x00 && s[1] == 0x0F && s[2] == 0xAC) {
            switch (s[3]) {
                case 1: case 3: case 5: ent = true; break;
                case 2: case 4: case 6: psk = true; break;
                case 8: case 9: sae = true; break;
                case 18: owe = true; break;
                default: psk = true; break;  // an AKM we do not know: treat as password-based, not as open
            }
        } else {
            psk = true;
        }
    }
    off += (size_t)akm_count * 4;
    if (off + 2 <= len) {
        uint16_t caps = rd16(ie + off);
        f->pmf_required = (caps & RSN_CAP_MFPR) != 0;
        f->pmf_capable = (caps & RSN_CAP_MFPC) != 0 || f->pmf_required;
    }
    if (owe) f->security = WG_SEC_OWE;
    else if (ent) f->security = WG_SEC_ENTERPRISE;
    else if (sae && psk) f->security = WG_SEC_WPA2_WPA3;
    else if (sae) f->security = WG_SEC_WPA3;
    else f->security = WG_SEC_WPA2;
}

// Walks information elements. Returns false if one runs past the end of the frame.
static bool parse_ies(const uint8_t *ies, size_t len, wg_frame_t *f, bool *saw_rsn, bool *saw_wpa, bool cut_off)
{
    size_t off = 0;
    while (off < len) {
        if (off + 2 > len) {
            if (cut_off) { f->partial = true; return true; }
            return false;
        }
        uint8_t id = ies[off];
        uint8_t ilen = ies[off + 1];
        if (off + 2 + (size_t)ilen > len) {
            if (cut_off) { f->partial = true; return true; }
            return false;
        }
        const uint8_t *body = ies + off + 2;
        switch (id) {
            case IE_SSID:
                if (!f->ssid_present) {
                    f->ssid_present = true;
                    uint8_t n = ilen > WG_SSID_MAX ? WG_SSID_MAX : ilen;
                    memcpy(f->ssid, body, n);
                    f->ssid[n] = '\0';
                    f->ssid_len = n;
                    bool all_zero = true;
                    for (uint8_t i = 0; i < n; i++) {
                        if (body[i] != 0) { all_zero = false; break; }
                    }
                    f->ssid_hidden = (n == 0) || all_zero;
                }
                break;
            case IE_DS_PARAMS:
                if (ilen >= 1 && f->channel_in_frame == 0) f->channel_in_frame = body[0];
                break;
            case IE_HT_OPERATION:
                // First byte is the primary channel; DS params (when present) take precedence.
                if (ilen >= 1 && f->channel_in_frame == 0) f->channel_in_frame = body[0];
                break;
            case IE_RSN:
                *saw_rsn = true;
                parse_rsn(body, ilen, f);
                break;
            case IE_VENDOR:
                // Microsoft OUI 00:50:F2, type 1 = WPA (version 1) information element.
                if (ilen >= 4 && body[0] == 0x00 && body[1] == 0x50 && body[2] == 0xF2 && body[3] == 0x01) {
                    *saw_wpa = true;
                }
                break;
            default:
                break;
        }
        off += 2 + (size_t)ilen;
    }
    return true;
}

wg_parse_status_t wg_parse_frame(const uint8_t *data, size_t len, wg_frame_t *out)
{
    return wg_parse_frame_ex(data, len, false, out);
}

wg_parse_status_t wg_parse_frame_ex(const uint8_t *data, size_t len, bool cut_off, wg_frame_t *out)
{
    memset(out, 0, sizeof(*out));
    out->kind = WG_FRAME_OTHER;
    out->security = WG_SEC_UNKNOWN;

    if (data == NULL || len < MGMT_HEADER_LEN) return WG_PARSE_TOO_SHORT;

    uint8_t fc0 = data[0];
    uint8_t fc1 = data[1];
    if ((fc0 & 0x03) != 0) return WG_PARSE_BAD_VERSION;
    if (((fc0 >> 2) & 0x03) != FC_TYPE_MGMT) return WG_PARSE_NOT_MGMT;

    uint8_t subtype = (uint8_t)(fc0 >> 4);
    out->subtype = subtype;
    out->protected_frame = (fc1 & FC_PROTECTED) != 0;
    memcpy(out->dst, data + 4, 6);
    memcpy(out->src, data + 10, 6);
    memcpy(out->bssid, data + 16, 6);

    size_t off = MGMT_HEADER_LEN;
    if (fc1 & FC_ORDER) off += HT_CONTROL_LEN;
    if (off > len) return WG_PARSE_TRUNCATED;
    const uint8_t *body = data + off;
    size_t blen = len - off;

    bool saw_rsn = false, saw_wpa = false;

    switch (subtype) {
        case 8:   // beacon
        case 5: { // probe response
            out->kind = (subtype == 8) ? WG_FRAME_BEACON : WG_FRAME_PROBE_RESPONSE;
            if (blen < 12) return WG_PARSE_TRUNCATED;  // timestamp(8) interval(2) capability(2)
            out->beacon_interval_tu = rd16(body + 8);
            out->capability = rd16(body + 10);
            if (!parse_ies(body + 12, blen - 12, out, &saw_rsn, &saw_wpa, cut_off)) return WG_PARSE_TRUNCATED;
            if (!saw_rsn) {
                if (saw_wpa) out->security = WG_SEC_WPA;
                else if (out->partial) out->security = WG_SEC_UNKNOWN;  // the RSN element may be past the cut
                else if (out->capability & CAP_PRIVACY) out->security = WG_SEC_WEP;
                else out->security = WG_SEC_OPEN;
            }
            break;
        }
        case 4:   // probe request: IEs start right after the header
            out->kind = WG_FRAME_PROBE_REQUEST;
            if (!parse_ies(body, blen, out, &saw_rsn, &saw_wpa, cut_off)) return WG_PARSE_TRUNCATED;
            break;
        case 0:   // association request: capability(2) listen interval(2) then IEs
            out->kind = WG_FRAME_ASSOC_REQUEST;
            if (blen < 4) return WG_PARSE_TRUNCATED;
            if (!parse_ies(body + 4, blen - 4, out, &saw_rsn, &saw_wpa, cut_off)) return WG_PARSE_TRUNCATED;
            break;
        case 2:   // reassociation request: capability(2) listen interval(2) current AP(6) then IEs
            out->kind = WG_FRAME_REASSOC_REQUEST;
            if (blen < 10) return WG_PARSE_TRUNCATED;
            if (!parse_ies(body + 10, blen - 10, out, &saw_rsn, &saw_wpa, cut_off)) return WG_PARSE_TRUNCATED;
            break;
        case 12:  // deauthentication
        case 10:  // disassociation
            out->kind = (subtype == 12) ? WG_FRAME_DEAUTH : WG_FRAME_DISASSOC;
            // A protected frame carries encrypted contents we cannot read; the reason code is only
            // meaningful when the frame is not protected. Callers still count the frame.
            if (blen >= 2 && !out->protected_frame) out->reason_code = rd16(body);
            break;
        default:
            break;
    }
    return WG_PARSE_OK;
}

const char *wg_security_name(wg_security_t sec)
{
    switch (sec) {
        case WG_SEC_OPEN: return "OPEN";
        case WG_SEC_WEP: return "WEP";
        case WG_SEC_WPA: return "WPA";
        case WG_SEC_WPA2: return "WPA2";
        case WG_SEC_WPA2_WPA3: return "WPA2/WPA3";
        case WG_SEC_WPA3: return "WPA3";
        case WG_SEC_ENTERPRISE: return "ENTERPRISE";
        case WG_SEC_OWE: return "OWE";
        default: return "UNKNOWN";
    }
}

const char *wg_band_name(uint8_t channel)
{
    if (channel >= 1 && channel <= 14) return "2.4GHz";
    if (channel >= 32 && channel <= 177) return "5GHz";
    return "unknown";
}

void wg_format_mac(const uint8_t mac[6], char *out)
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

size_t wg_sanitize_ssid(const uint8_t *ssid, size_t len, char *out, size_t outsize)
{
    size_t o = 0;
    size_t i = 0;
    if (outsize == 0) return 0;
    while (i < len && o + 1 < outsize) {
        uint8_t c = ssid[i];
        size_t need = 0;  // continuation bytes expected
        if (c < 0x20 || c == 0x7F) {
            out[o++] = '?';
            i++;
            continue;
        }
        if (c < 0x80) {
            out[o++] = (char)c;
            i++;
            continue;
        }
        if (c >= 0xC2 && c <= 0xDF) need = 1;
        else if (c >= 0xE0 && c <= 0xEF) need = 2;
        else if (c >= 0xF0 && c <= 0xF4) need = 3;
        bool ok = need > 0 && i + need < len;  // all continuation bytes must lie inside the SSID
        if (ok) {
            for (size_t k = 1; k <= need; k++) {
                if (i + k >= len || (ssid[i + k] & 0xC0) != 0x80) { ok = false; break; }
            }
        }
        if (ok && c == 0xE0 && ssid[i + 1] < 0xA0) ok = false;   // overlong
        if (ok && c == 0xED && ssid[i + 1] >= 0xA0) ok = false;  // UTF-16 surrogates
        if (ok && c == 0xF0 && ssid[i + 1] < 0x90) ok = false;   // overlong
        if (ok && c == 0xF4 && ssid[i + 1] >= 0x90) ok = false;  // above U+10FFFF
        if (ok && o + need + 1 < outsize) {
            for (size_t k = 0; k <= need; k++) out[o++] = (char)ssid[i + k];
            i += need + 1;
        } else if (ok) {
            break;  // no room for the whole character: stop rather than cut it in half
        } else {
            out[o++] = '?';
            i++;
        }
    }
    out[o] = '\0';
    return o;
}
