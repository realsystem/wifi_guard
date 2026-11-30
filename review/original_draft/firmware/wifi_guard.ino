/*
 * Wi-Fi Guard v1 — ESP8266 passive 2.4 GHz AP inventory sensor
 *
 * Board: NodeMCU 1.0 (ESP-12E Module)
 * Core: ESP8266 Arduino Core 3.x
 * Serial: 115200 baud, JSON Lines
 *
 * Defensive scope:
 *   - Passive beacon scan only (WIFI_SCAN_TYPE_PASSIVE).
 *   - No AP association, probe transmission, packet injection, or deauth.
 *
 * The SDK callback provides a scaninfo structure whose pbss member is a
 * linked queue of bss_info records. These records are consumed in the
 * callback and must not be retained after the callback returns.
 */

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <user_interface.h>
#include <string.h>

static const char *SENSOR_ID = "wifi_guard_01";
static const uint32_t SCAN_INTERVAL_MS = 30000UL;
static const uint32_t HEARTBEAT_INTERVAL_MS = 15000UL;
static const uint32_t PASSIVE_DWELL_MS = 300UL;
static const uint8_t FIRST_CHANNEL = 1;
static const uint8_t LAST_CHANNEL = 11; // US 2.4 GHz channels

static uint32_t lastScanStart = 0;
static uint32_t lastHeartbeat = 0;
static uint32_t scanId = 0;
static bool scanInProgress = false;
static bool scanRequested = false;

static void printJsonString(const uint8_t *bytes, size_t len) {
  Serial.write('"');
  for (size_t i = 0; i < len; ++i) {
    const uint8_t c = bytes[i];
    if (c == '"' || c == '\\') {
      Serial.write('\\');
      Serial.write(c);
    } else if (c >= 0x20 && c <= 0x7e) {
      Serial.write(c);
    } else {
      // Preserve non-ASCII SSID bytes as \u00XX to keep JSON valid.
      char escaped[7];
      snprintf(escaped, sizeof(escaped), "\\u%04x", c);
      Serial.print(escaped);
    }
  }
  Serial.write('"');
}

static const char *authName(AUTH_MODE mode) {
  switch (mode) {
    case AUTH_OPEN: return "OPEN";
    case AUTH_WEP: return "WEP";
    case AUTH_WPA_PSK: return "WPA";
    case AUTH_WPA2_PSK: return "WPA2";
    case AUTH_WPA_WPA2_PSK: return "WPA_WPA2";
    default: return "UNKNOWN";
  }
}

static void printBssid(const uint8_t mac[6]) {
  char value[18];
  snprintf(value, sizeof(value), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  Serial.print('"');
  Serial.print(value);
  Serial.print('"');
}

static void emitError(const char *message) {
  Serial.print("{\"type\":\"error\",\"sensor\":\"");
  Serial.print(SENSOR_ID);
  Serial.print("\",\"uptime_ms\":");
  Serial.print(millis());
  Serial.print(",\"message\":\"");
  // Fixed internal messages only; no user-provided strings here.
  Serial.print(message);
  Serial.println("\"}");
}

static void scanDone(void *arg, STATUS status) {
  scanInProgress = false;

  if (status != OK || arg == nullptr) {
    emitError("passive_scan_failed");
    return;
  }

  scaninfo *result = static_cast<scaninfo *>(arg);
  uint16_t count = 0;

  if (result->pbss != nullptr) {
    struct bss_info *ap = STAILQ_FIRST(result->pbss);
    while (ap != nullptr) {
      ++count;
      Serial.print("{\"type\":\"observation\",\"sensor\":\"");
      Serial.print(SENSOR_ID);
      Serial.print("\",\"scan_id\":");
      Serial.print(scanId);
      Serial.print(",\"uptime_ms\":");
      Serial.print(millis());
      Serial.print(",\"ssid\":");
      printJsonString(ap->ssid, ap->ssid_len);
      Serial.print(",\"bssid\":");
      printBssid(ap->bssid);
      Serial.print(",\"channel\":");
      Serial.print(ap->channel);
      Serial.print(",\"rssi\":");
      Serial.print(static_cast<int>(ap->rssi));
      Serial.print(",\"auth\":\"");
      Serial.print(authName(ap->authmode));
      Serial.print("\",\"hidden\":");
      Serial.print((ap->is_hidden || ap->ssid_len == 0) ? "true" : "false");
      Serial.println("}");

      ap = STAILQ_NEXT(ap, next);
      yield();
    }
  }

  Serial.print("{\"type\":\"scan_complete\",\"sensor\":\"");
  Serial.print(SENSOR_ID);
  Serial.print("\",\"scan_id\":");
  Serial.print(scanId);
  Serial.print(",\"uptime_ms\":");
  Serial.print(millis());
  Serial.print(",\"network_count\":");
  Serial.print(count);
  Serial.println("}");
}

static void startPassiveScan() {
  if (scanInProgress) return;

  struct scan_config config;
  memset(&config, 0, sizeof(config));
  config.ssid = nullptr;
  config.bssid = nullptr;
  config.channel = 0;        // all channels
  config.show_hidden = 1;
  config.scan_type = WIFI_SCAN_TYPE_PASSIVE;
  config.scan_time.passive = PASSIVE_DWELL_MS;

  ++scanId;
  scanInProgress = true;
  lastScanStart = millis();

  const bool started = wifi_station_scan(&config, scanDone);
  if (!started) {
    scanInProgress = false;
    emitError("scan_start_rejected");
  }
}

void setup() {
  Serial.begin(115200);
  Serial.setDebugOutput(false);
  delay(250);

  // Start in station mode but never associate with an AP.
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  wifi_station_set_auto_connect(0);
  wifi_station_set_reconnect_policy(false);
  delay(100);

  Serial.print("{\"type\":\"boot\",\"sensor\":\"");
  Serial.print(SENSOR_ID);
  Serial.print("\",\"chip_id\":\"");
  Serial.print(ESP.getChipId(), HEX);
  Serial.print("\",\"core\":\"");
  Serial.print(ESP.getCoreVersion());
  Serial.println("\"}");

  scanRequested = true;
}

void loop() {
  const uint32_t now = millis();

  if (now - lastHeartbeat >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeat = now;
    Serial.print("{\"type\":\"heartbeat\",\"sensor\":\"");
    Serial.print(SENSOR_ID);
    Serial.print("\",\"uptime_ms\":");
    Serial.print(now);
    Serial.print(",\"free_heap\":");
    Serial.print(ESP.getFreeHeap());
    Serial.println("}");
  }

  if (!scanInProgress &&
      (scanRequested || (now - lastScanStart >= SCAN_INTERVAL_MS))) {
    scanRequested = false;
    startPassiveScan();
  }

  yield();
}
