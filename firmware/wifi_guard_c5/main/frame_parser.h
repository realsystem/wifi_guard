#pragma once
// 802.11 management-frame parser. Pure C with no ESP-IDF dependency, so it can be unit-tested on a
// PC (see ../test/). It only READS bytes handed to it; there is no code here that builds or sends
// a frame. All input is untrusted radio data: every read is bounds-checked and malformed frames
// are rejected with an error code, never a crash.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WG_SSID_MAX 32

typedef enum {
    WG_FRAME_OTHER = 0,       // management frame we do not analyse (action, auth, ...)
    WG_FRAME_BEACON,
    WG_FRAME_PROBE_RESPONSE,
    WG_FRAME_PROBE_REQUEST,
    WG_FRAME_ASSOC_REQUEST,
    WG_FRAME_REASSOC_REQUEST,
    WG_FRAME_DEAUTH,
    WG_FRAME_DISASSOC,
} wg_frame_kind_t;

typedef enum {
    WG_SEC_UNKNOWN = 0,
    WG_SEC_OPEN,
    WG_SEC_WEP,
    WG_SEC_WPA,         // WPA1 vendor element only
    WG_SEC_WPA2,        // RSN, PSK or similar, no SAE
    WG_SEC_WPA2_WPA3,   // RSN, PSK and SAE (transition mode)
    WG_SEC_WPA3,        // RSN, SAE only
    WG_SEC_ENTERPRISE,  // RSN with 802.1X
    WG_SEC_OWE,         // opportunistic wireless encryption (encrypted, no password)
} wg_security_t;

typedef enum {
    WG_PARSE_OK = 0,
    WG_PARSE_TOO_SHORT,      // shorter than a management header
    WG_PARSE_NOT_MGMT,       // frame type is not management
    WG_PARSE_BAD_VERSION,    // protocol version is not 0
    WG_PARSE_TRUNCATED,      // body or an information element runs past the end
} wg_parse_status_t;

typedef struct {
    wg_frame_kind_t kind;
    uint8_t subtype;
    bool protected_frame;      // "protected frame" bit (802.11w management protection)
    uint8_t dst[6];            // address 1
    uint8_t src[6];            // address 2
    uint8_t bssid[6];          // address 3
    // SSID information element, when present. ssid_present false = no SSID element at all.
    bool ssid_present;
    uint8_t ssid_len;
    char ssid[WG_SSID_MAX + 1];  // NUL-terminated; bytes are NOT sanitised (callers escape on output)
    bool ssid_hidden;          // empty or all-zero SSID in a beacon/probe response
    // Channel taken from the frame itself (DS parameter set or HT operation), 0 if absent.
    // Callers fall back to the receive channel from the radio metadata.
    uint8_t channel_in_frame;
    // Beacon / probe response only.
    uint16_t beacon_interval_tu;
    uint16_t capability;
    wg_security_t security;
    bool pmf_capable;          // RSN capabilities: management frame protection capable
    bool pmf_required;
    // Deauth / disassoc only.
    uint16_t reason_code;
    // Set when the input was a cut-off copy of a longer frame (lenient parse): elements after the cut
    // are unknown, so `security` stays WG_SEC_UNKNOWN unless an RSN/WPA element was seen before the cut.
    bool partial;
} wg_frame_t;

// Parses one management frame (starting at the frame control field, FCS already removed).
// `out` is fully initialised on every return, including errors.
wg_parse_status_t wg_parse_frame(const uint8_t *data, size_t len, wg_frame_t *out);

// Same, for a copy that may have been cut off at `len` bytes (the receive path keeps a fixed-size
// snapshot). With cut_off true an element running past the end is not an error: parsing stops there
// and out->partial is set. Fixed header and fixed fields must still be complete.
wg_parse_status_t wg_parse_frame_ex(const uint8_t *data, size_t len, bool cut_off, wg_frame_t *out);

// "WPA2", "OPEN", ... (static strings)
const char *wg_security_name(wg_security_t sec);

// Band for a Wi-Fi channel number: "2.4GHz" for 1-14, "5GHz" for 32-177, "unknown" otherwise.
const char *wg_band_name(uint8_t channel);

// Copies an SSID (arbitrary bytes chosen by whoever runs the AP) into out as valid UTF-8 with no control
// characters: valid multi-byte UTF-8 is kept, control bytes and invalid sequences become '?'.
// out is always NUL-terminated; returns the number of bytes written (excluding the NUL).
// outsize must be at least 1; 4 * WG_SSID_MAX + 1 always fits any SSID.
size_t wg_sanitize_ssid(const uint8_t *ssid, size_t len, char *out, size_t outsize);

// Formats "aa:bb:cc:dd:ee:ff" (upper case) into out (at least 18 bytes).
void wg_format_mac(const uint8_t mac[6], char *out);
