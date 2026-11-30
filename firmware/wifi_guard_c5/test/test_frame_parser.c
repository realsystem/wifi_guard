// Host-side unit tests for frame_parser.c, using synthetic frames only (nothing is received or
// transmitted). Build and run on a PC with any C compiler:
//   cc -Wall -Wextra -Werror -I../main test_frame_parser.c ../main/frame_parser.c -o test_frame_parser && ./test_frame_parser
// Exit code 0 = all passed.

#include <stdio.h>
#include <string.h>
#include "frame_parser.h"

static int g_failed = 0;
static int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failed++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);               \
        }                                                                        \
    } while (0)

static const uint8_t DST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const uint8_t SRC[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};
static const uint8_t BSS[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};

// Builds a management header for the given subtype. flags1 = frame control byte 1.
static size_t header(uint8_t *b, uint8_t subtype, uint8_t flags1, const uint8_t *dst, const uint8_t *src,
                     const uint8_t *bssid)
{
    memset(b, 0, 24);
    b[0] = (uint8_t)(subtype << 4);  // version 0, type 0 (management)
    b[1] = flags1;
    memcpy(b + 4, dst, 6);
    memcpy(b + 10, src, 6);
    memcpy(b + 16, bssid, 6);
    return 24;
}

static size_t ie(uint8_t *b, uint8_t id, const uint8_t *data, uint8_t len)
{
    b[0] = id;
    b[1] = len;
    memcpy(b + 2, data, len);
    return (size_t)len + 2;
}

// Beacon fixed fields: timestamp(8), interval(2) = 100 TU, capability(2).
static size_t beacon_fixed(uint8_t *b, uint16_t capability)
{
    memset(b, 0, 8);
    b[8] = 100;
    b[9] = 0;
    b[10] = (uint8_t)(capability & 0xff);
    b[11] = (uint8_t)(capability >> 8);
    return 12;
}

static size_t rsn(uint8_t *b, const uint8_t *akms, int akm_count, uint16_t caps)
{
    uint8_t body[64];
    size_t n = 0;
    body[n++] = 1; body[n++] = 0;                                   // version
    body[n++] = 0x00; body[n++] = 0x0F; body[n++] = 0xAC; body[n++] = 4;  // group cipher CCMP
    body[n++] = 1; body[n++] = 0;                                   // one pairwise cipher
    body[n++] = 0x00; body[n++] = 0x0F; body[n++] = 0xAC; body[n++] = 4;  // CCMP
    body[n++] = (uint8_t)akm_count; body[n++] = 0;
    for (int i = 0; i < akm_count; i++) {
        body[n++] = 0x00; body[n++] = 0x0F; body[n++] = 0xAC; body[n++] = akms[i];
    }
    body[n++] = (uint8_t)(caps & 0xff); body[n++] = (uint8_t)(caps >> 8);
    return ie(b, 48, body, (uint8_t)n);
}

static size_t build_beacon(uint8_t *f, const char *ssid, uint8_t channel, uint16_t cap, const uint8_t *akms,
                           int akm_count, uint16_t rsn_caps, bool wpa1)
{
    size_t n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, cap);
    n += ie(f + n, 0, (const uint8_t *)ssid, (uint8_t)strlen(ssid));
    if (channel) n += ie(f + n, 3, &channel, 1);
    if (akm_count > 0) n += rsn(f + n, akms, akm_count, rsn_caps);
    if (wpa1) {
        const uint8_t v[] = {0x00, 0x50, 0xF2, 0x01, 0x01, 0x00};
        n += ie(f + n, 221, v, sizeof(v));
    }
    return n;
}

static void test_open_beacon(void)
{
    uint8_t f[256];
    size_t n = build_beacon(f, "CafeFree", 6, 0x0001, NULL, 0, 0, false);
    wg_frame_t o;
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_BEACON);
    CHECK(strcmp(o.ssid, "CafeFree") == 0);
    CHECK(o.ssid_len == 8);
    CHECK(!o.ssid_hidden);
    CHECK(o.channel_in_frame == 6);
    CHECK(o.security == WG_SEC_OPEN);
    CHECK(o.beacon_interval_tu == 100);
    CHECK(memcmp(o.bssid, BSS, 6) == 0);
}

static void test_wep_and_wpa1(void)
{
    uint8_t f[256];
    wg_frame_t o;
    size_t n = build_beacon(f, "Old", 1, 0x0011, NULL, 0, 0, false);  // privacy bit, no RSN
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_WEP);
    n = build_beacon(f, "Older", 1, 0x0011, NULL, 0, 0, true);  // WPA1 vendor element
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_WPA);
}

static void test_rsn_variants(void)
{
    uint8_t f[256];
    wg_frame_t o;
    const uint8_t psk[] = {2};
    const uint8_t sae[] = {8};
    const uint8_t both[] = {2, 8};
    const uint8_t ent[] = {1};
    const uint8_t owe[] = {18};
    size_t n = build_beacon(f, "Home", 36, 0x0011, psk, 1, 0x0000, false);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_WPA2);
    CHECK(!o.pmf_capable && !o.pmf_required);
    n = build_beacon(f, "Home", 36, 0x0011, sae, 1, 0x00C0, false);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_WPA3);
    CHECK(o.pmf_capable && o.pmf_required);
    n = build_beacon(f, "Home", 36, 0x0011, both, 2, 0x0080, false);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_WPA2_WPA3);
    CHECK(o.pmf_capable && !o.pmf_required);
    n = build_beacon(f, "Corp", 44, 0x0011, ent, 1, 0, false);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_ENTERPRISE);
    n = build_beacon(f, "Guest", 149, 0x0011, owe, 1, 0x00C0, false);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_OWE);
    CHECK(o.channel_in_frame == 149);
}

static void test_hidden_ssid(void)
{
    uint8_t f[256];
    wg_frame_t o;
    size_t n = build_beacon(f, "", 11, 0x0011, NULL, 0, 0, false);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.ssid_present && o.ssid_len == 0 && o.ssid_hidden);
    // Zero-filled SSID of nonzero length is also "hidden".
    n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, 0x0011);
    const uint8_t zeros[4] = {0, 0, 0, 0};
    n += ie(f + n, 0, zeros, 4);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.ssid_hidden);
}

static void test_ssid_limits_and_binary(void)
{
    uint8_t f[300];
    wg_frame_t o;
    size_t n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, 0x0001);
    uint8_t big[40];
    memset(big, 'A', sizeof(big));
    n += ie(f + n, 0, big, 40);  // 40 bytes is illegal (max 32): must be clamped, not overflow
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.ssid_len == 32);
    CHECK(o.ssid[32] == '\0');
    // Non-printable bytes are preserved verbatim (callers escape on output).
    n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, 0x0001);
    const uint8_t weird[] = {'a', 0x07, '"', '\\', 0xC3};
    n += ie(f + n, 0, weird, sizeof(weird));
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.ssid_len == 5 && o.ssid[1] == 0x07);
}

static void test_ht_operation_channel(void)
{
    // 5 GHz beacons have no DS parameter set; the primary channel comes from the HT operation element.
    uint8_t f[256];
    wg_frame_t o;
    size_t n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, 0x0011);
    n += ie(f + n, 0, (const uint8_t *)"Five", 4);
    const uint8_t ht[] = {40, 0, 0, 0, 0, 0};
    n += ie(f + n, 61, ht, sizeof(ht));
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.channel_in_frame == 40);
    CHECK(strcmp(wg_band_name(o.channel_in_frame), "5GHz") == 0);
    CHECK(strcmp(wg_band_name(6), "2.4GHz") == 0);
    CHECK(strcmp(wg_band_name(0), "unknown") == 0);
}

static void test_deauth_and_disassoc(void)
{
    uint8_t f[64];
    wg_frame_t o;
    const uint8_t client[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    size_t n = header(f, 12, 0, client, BSS, BSS);  // AP -> client
    f[n++] = 7;  // reason 7: class 3 frame from non-associated station
    f[n++] = 0;
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_DEAUTH);
    CHECK(o.reason_code == 7);
    CHECK(memcmp(o.dst, client, 6) == 0);
    CHECK(memcmp(o.src, BSS, 6) == 0);
    CHECK(!o.protected_frame);

    n = header(f, 10, 0, DST, SRC, BSS);
    f[n++] = 1; f[n++] = 0;
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_DISASSOC);
    CHECK(o.reason_code == 1);

    // Protected (802.11w) deauth: counted, reason is not read.
    n = header(f, 12, 0x40, client, BSS, BSS);
    f[n++] = 0xAB; f[n++] = 0xCD;
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_DEAUTH && o.protected_frame && o.reason_code == 0);

    // A deauth with no body at all is still a deauth (reason unknown).
    n = header(f, 12, 0, client, BSS, BSS);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_DEAUTH && o.reason_code == 0);
}

static void test_client_frames(void)
{
    uint8_t f[200];
    wg_frame_t o;
    const uint8_t client[6] = {0x02, 0x22, 0x33, 0x44, 0x55, 0x66};
    // Association request: dst = AP, src = client, bssid = AP.
    size_t n = header(f, 0, 0, BSS, client, BSS);
    f[n++] = 0x11; f[n++] = 0x00;  // capability
    f[n++] = 0x0A; f[n++] = 0x00;  // listen interval
    n += ie(f + n, 0, (const uint8_t *)"HomeNet", 7);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_ASSOC_REQUEST);
    CHECK(memcmp(o.src, client, 6) == 0);
    CHECK(strcmp(o.ssid, "HomeNet") == 0);

    // Reassociation request has the current AP address before the elements.
    n = header(f, 2, 0, BSS, client, BSS);
    f[n++] = 0x11; f[n++] = 0x00; f[n++] = 0x0A; f[n++] = 0x00;
    memcpy(f + n, SRC, 6);
    n += 6;
    n += ie(f + n, 0, (const uint8_t *)"HomeNet", 7);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_REASSOC_REQUEST);
    CHECK(strcmp(o.ssid, "HomeNet") == 0);

    // Probe request: broadcast SSID (wildcard) and a directed one. A probe is NOT an association.
    n = header(f, 4, 0, DST, client, DST);
    n += ie(f + n, 0, (const uint8_t *)"", 0);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.kind == WG_FRAME_PROBE_REQUEST && o.ssid_len == 0);
}

static void test_ht_control_field(void)
{
    // Order bit set: 4 bytes of HT control sit between header and body.
    uint8_t f[200];
    wg_frame_t o;
    size_t n = header(f, 8, 0x80, DST, SRC, BSS);
    memset(f + n, 0xEE, 4);  // HT control
    n += 4;
    n += beacon_fixed(f + n, 0x0001);
    n += ie(f + n, 0, (const uint8_t *)"Ht", 2);
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(strcmp(o.ssid, "Ht") == 0);
}

static void test_malformed_input(void)
{
    uint8_t f[256];
    wg_frame_t o;
    CHECK(wg_parse_frame(NULL, 0, &o) == WG_PARSE_TOO_SHORT);
    CHECK(wg_parse_frame(f, 10, &o) == WG_PARSE_TOO_SHORT);

    // Data frame (type 2) and control frame (type 1) are not management frames.
    memset(f, 0, sizeof(f));
    f[0] = 0x08;
    CHECK(wg_parse_frame(f, 40, &o) == WG_PARSE_NOT_MGMT);
    f[0] = 0x04;
    CHECK(wg_parse_frame(f, 40, &o) == WG_PARSE_NOT_MGMT);
    f[0] = 0x81;  // protocol version 1
    CHECK(wg_parse_frame(f, 40, &o) == WG_PARSE_BAD_VERSION);

    // Beacon whose SSID element claims more bytes than the frame has.
    size_t n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, 0x0001);
    f[n++] = 0;
    f[n++] = 50;
    f[n++] = 'x';
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_TRUNCATED);

    // Beacon body shorter than its fixed fields.
    n = header(f, 8, 0, DST, SRC, BSS);
    n += 5;
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_TRUNCATED);

    // Element header cut in half.
    n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, 0x0001);
    f[n++] = 3;
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_TRUNCATED);

    // RSN element with absurd counts must not read out of bounds (checked by the length math, and by tools like ASan).
    n = header(f, 8, 0, DST, SRC, BSS);
    n += beacon_fixed(f + n, 0x0011);
    const uint8_t bad_rsn[] = {1, 0, 0x00, 0x0F, 0xAC, 4, 0xFF, 0xFF, 0, 0};
    n += ie(f + n, 48, bad_rsn, sizeof(bad_rsn));
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_OK);
    CHECK(o.security == WG_SEC_WPA2);  // an RSN element is still evidence of encryption, never "open"

    // Order bit set but the frame ends inside the HT control field.
    n = header(f, 8, 0x80, DST, SRC, BSS);
    n += 2;
    CHECK(wg_parse_frame(f, n, &o) == WG_PARSE_TRUNCATED);

    // Output is initialised even on errors.
    CHECK(wg_parse_frame(f, 3, &o) == WG_PARSE_TOO_SHORT);
    CHECK(o.kind == WG_FRAME_OTHER && o.ssid_len == 0 && o.security == WG_SEC_UNKNOWN);
}

static void test_formatting(void)
{
    char s[18];
    const uint8_t m[6] = {0x0a, 0xbc, 0xde, 0x01, 0x23, 0xff};
    wg_format_mac(m, s);
    CHECK(strcmp(s, "0A:BC:DE:01:23:FF") == 0);
    CHECK(strcmp(wg_security_name(WG_SEC_WPA2_WPA3), "WPA2/WPA3") == 0);
    CHECK(strcmp(wg_security_name(WG_SEC_UNKNOWN), "UNKNOWN") == 0);
}

static void test_sanitize_ssid(void)
{
    char out[4 * WG_SSID_MAX + 1];
    const uint8_t plain[] = {'H', 'o', 'm', 'e'};
    CHECK(wg_sanitize_ssid(plain, 4, out, sizeof(out)) == 4 && strcmp(out, "Home") == 0);
    // Control bytes, quote and backslash: controls become '?', printable ASCII is kept (JSON escaping is the caller's job).
    const uint8_t ctl[] = {'a', 0x07, 0x00, 0x7F, '"', 0x5C};
    CHECK(wg_sanitize_ssid(ctl, sizeof(ctl), out, sizeof(out)) == 6);
    CHECK(strcmp(out, "a???\"\\") == 0);
    // Valid UTF-8 survives: "cafÃ©" and a 4-byte emoji U+1F600.
    const uint8_t u2[] = {'c', 'a', 'f', 0xC3, 0xA9};
    CHECK(wg_sanitize_ssid(u2, sizeof(u2), out, sizeof(out)) == 5 && memcmp(out, u2, 5) == 0);
    const uint8_t u4[] = {0xF0, 0x9F, 0x98, 0x80};
    CHECK(wg_sanitize_ssid(u4, sizeof(u4), out, sizeof(out)) == 4 && memcmp(out, u4, 4) == 0);
    // Invalid: lone continuation byte, truncated sequence at the end, overlong, surrogate, 0xFF.
    const uint8_t bad1[] = {'x', 0x80, 'y'};
    CHECK(wg_sanitize_ssid(bad1, sizeof(bad1), out, sizeof(out)) == 3 && strcmp(out, "x?y") == 0);
    const uint8_t bad2[] = {'x', 0xE2, 0x82};
    CHECK(wg_sanitize_ssid(bad2, sizeof(bad2), out, sizeof(out)) == 3 && strcmp(out, "x??") == 0);
    const uint8_t bad3[] = {0xC0, 0xAF};
    CHECK(strcmp((wg_sanitize_ssid(bad3, sizeof(bad3), out, sizeof(out)), out), "??") == 0);
    const uint8_t bad4[] = {0xED, 0xA0, 0x80};
    CHECK(strcmp((wg_sanitize_ssid(bad4, sizeof(bad4), out, sizeof(out)), out), "???") == 0);
    const uint8_t bad5[] = {0xFF};
    CHECK(strcmp((wg_sanitize_ssid(bad5, sizeof(bad5), out, sizeof(out)), out), "?") == 0);
    // Small output buffer: always NUL-terminated, never writes past it, never splits a character.
    char tiny[4];
    CHECK(wg_sanitize_ssid(u4, sizeof(u4), tiny, sizeof(tiny)) == 0 && tiny[0] == 0);
    CHECK(wg_sanitize_ssid(plain, 4, tiny, sizeof(tiny)) == 3 && strcmp(tiny, "Hom") == 0);
    CHECK(wg_sanitize_ssid(plain, 0, out, sizeof(out)) == 0 && out[0] == 0);
}

static void test_cut_off_copy(void)
{
    // A long beacon copied into a fixed buffer is cut off. Lenient parsing keeps what is complete.
    uint8_t f[256];
    wg_frame_t o;
    const uint8_t psk[] = {2};
    size_t n = build_beacon(f, "LongBeacon", 36, 0x0011, psk, 1, 0, true);
    CHECK(wg_parse_frame(f, n - 3, &o) == WG_PARSE_TRUNCATED);  // strict: the last element is cut
    CHECK(wg_parse_frame_ex(f, n - 3, true, &o) == WG_PARSE_OK);
    CHECK(o.partial);
    CHECK(strcmp(o.ssid, "LongBeacon") == 0);
    CHECK(o.security == WG_SEC_WPA2);  // RSN came before the cut
    // Cut before the RSN element: security must be unknown, never "open" or "WEP".
    n = build_beacon(f, "NoRsnYet", 36, 0x0011, psk, 1, 0, false);
    size_t cut = 24 + 12 + 2 + 8 + 3;  // header + fixed fields + SSID element + DS element: RSN starts right after
    CHECK(wg_parse_frame_ex(f, cut + 1, true, &o) == WG_PARSE_OK);
    CHECK(o.partial);
    CHECK(o.security == WG_SEC_UNKNOWN);
    CHECK(strcmp(o.ssid, "NoRsnYet") == 0);
    // An uncut copy is not marked partial.
    CHECK(wg_parse_frame_ex(f, n, true, &o) == WG_PARSE_OK);
    CHECK(!o.partial && o.security == WG_SEC_WPA2);
    // The fixed fields must still be complete, even in lenient mode.
    CHECK(wg_parse_frame_ex(f, 24 + 6, true, &o) == WG_PARSE_TRUNCATED);
}

int main(void)
{
    test_open_beacon();
    test_wep_and_wpa1();
    test_rsn_variants();
    test_hidden_ssid();
    test_ssid_limits_and_binary();
    test_ht_operation_channel();
    test_deauth_and_disassoc();
    test_client_frames();
    test_ht_control_field();
    test_malformed_input();
    test_formatting();
    test_sanitize_ssid();
    test_cut_off_copy();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
