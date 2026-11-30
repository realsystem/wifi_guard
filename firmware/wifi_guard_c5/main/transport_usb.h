#pragma once
// USB-serial JSON-lines transport. This is the default and, in Phase 1, the only transport:
// one JSON object per line on the USB-Serial/JTAG console (same physical port esptool flashes
// through), matching the existing wifi_guard ESP8266 protocol's line-oriented style but adding
// the envelope fields Section 9 of the design requires (protocol_version, device_id,
// message_type, timestamp) to every message.
//
// This module only ever writes to stdout; it has no read/parse/command path in Phase 1 (that is
// added once config_manager needs a GET/SET interface, Section 8) and no transmit capability of
// any other kind — it cannot become a radio-transmit path by construction.

#include "cJSON.h"
#include "config_manager.h"

#define WG_PROTOCOL_VERSION 1

void transport_usb_init(const wg_config_t *cfg);

// Builds {"protocol_version":1,"device_id":"...","message_type":<message_type>,"timestamp":<unix_s>}
// ready for the caller to add message-specific fields to before calling transport_usb_send().
// Caller owns the result and must eventually transport_usb_send() or cJSON_Delete() it.
cJSON *transport_usb_envelope(const char *message_type);

// Serializes obj as a single compact JSON line, writes it to stdout followed by '\n', flushes,
// and deletes obj. Safe to call from any task (serializes access with a mutex) but must not be
// called from an ISR or a Wi-Fi/BLE receive callback (Section 9: never block a radio callback).
void transport_usb_send(cJSON *obj);
