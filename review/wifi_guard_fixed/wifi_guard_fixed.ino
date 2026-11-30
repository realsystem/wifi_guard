/*
 * Wi-Fi Guard v1 (reviewed fix) - ESP8266 passive 2.4 GHz AP inventory sensor
 *
 * Differences from the draft, each found on a real NodeMCU/ESP8266EX:
 *  1. WiFi.disconnect(true) switched the radio off (opmode 0), so wifi_station_scan() was
 *     rejected every time. The radio stays on in station mode and never associates.
 *  2. yield() inside the scan callback panics: the callback runs in SYS context
 *     ("Panic core_esp8266_main.cpp:191 __yield ... ctx: sys"). The callback now only
 *     copies the results into a static table; printing happens in loop().
 *  3. A scan that never finishes or keeps failing is detected (timeout, failure counter,
 *     restart) and shows up in the heartbeat, so "alive" can no longer hide "blind".
 *  4. SSID length is clamped to 32 bytes before it is read.
 *  5. A newline precedes the boot line: the chip prints ~300 bytes of boot-ROM noise without one,
 *     which swallowed the boot JSON.
 */

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <user_interface.h>
#include <string.h>

static const char *SENSOR_ID = "wifi_guard_01";
static const uint32_t SCAN_INTERVAL_MS = 30000UL;
static const uint32_t HEARTBEAT_INTERVAL_MS = 15000UL;
static const uint32_t PASSIVE_DWELL_MS = 300UL;
static const uint32_t SCAN_TIMEOUT_MS = 20000UL;
static const uint8_t MAX_APS = 64;
static const uint8_t MAX_CONSECUTIVE_FAILURES = 5;

struct ApRecord {
  uint8_t bssid[6];
  uint8_t ssid[32];
  uint8_t ssid_len;
  uint8_t channel;
  int8_t rssi;
  uint8_t auth;
  bool hidden;
};

static ApRecord aps[MAX_APS];
static volatile uint8_t apCount = 0;
static volatile uint16_t apSeen = 0;      // including those that did not fit in the table
static volatile bool resultsReady = false;
static volatile bool scanFailed = false;
static volatile bool scanInProgress = false;

static uint32_t lastScanStart = 0;
static uint32_t lastScanDone = 0;
static uint32_t lastHeartbeat = 0;
static uint32_t scanId = 0;
static uint32_t scansOk = 0;
static uint8_t consecutiveFailures = 0;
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
      char escaped[7];
      snprintf(escaped, sizeof(escaped), "\\u%04x", c);
      Serial.print(escaped);
    }
  }
  Serial.write('"');
}

static const char *authName(uint8_t mode) {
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
  Serial.print(message);  // fixed internal strings only
  Serial.println("\"}");
}

// Runs in SDK SYS context: no Serial, no delay(), no yield(), no heap allocation.
static void scanDone(void *arg, STATUS status) {
  if (status != OK || arg == nullptr) {
    scanFailed = true;
    scanInProgress = false;
    return;
  }
  scaninfo *result = static_cast<scaninfo *>(arg);
  uint8_t n = 0;
  uint16_t seen = 0;
  if (result->pbss != nullptr) {
    struct bss_info *ap = STAILQ_FIRST(result->pbss);
    while (ap != nullptr) {
      ++seen;
      if (n < MAX_APS) {
        ApRecord &r = aps[n++];
        memcpy(r.bssid, ap->bssid, 6);
        uint8_t len = ap->ssid_len;
        if (len > sizeof(r.ssid)) len = sizeof(r.ssid);
        memcpy(r.ssid, ap->ssid, len);
        r.ssid_len = len;
        r.channel = ap->channel;
        r.rssi = static_cast<int8_t>(ap->rssi);
        r.auth = static_cast<uint8_t>(ap->authmode);
        r.hidden = (ap->is_hidden || len == 0);
      }
      ap = STAILQ_NEXT(ap, next);
    }
  }
  apCount = n;
  apSeen = seen;
  resultsReady = true;
  scanInProgress = false;
}

static void startPassiveScan() {
  struct scan_config config;
  memset(&config, 0, sizeof(config));
  config.ssid = nullptr;
  config.bssid = nullptr;
  config.channel = 0;  // all channels allowed by the regulatory domain
  config.show_hidden = 1;
  config.scan_type = WIFI_SCAN_TYPE_PASSIVE;
  config.scan_time.passive = PASSIVE_DWELL_MS;

  ++scanId;
  lastScanStart = millis();
  scanInProgress = true;
  if (!wifi_station_scan(&config, scanDone)) {
    scanInProgress = false;
    ++consecutiveFailures;
    emitError("scan_start_rejected");
  }
}

static void reportResults() {
  const uint8_t n = apCount;
  for (uint8_t i = 0; i < n; ++i) {
    const ApRecord &r = aps[i];
    Serial.print("{\"type\":\"observation\",\"sensor\":\"");
    Serial.print(SENSOR_ID);
    Serial.print("\",\"scan_id\":");
    Serial.print(scanId);
    Serial.print(",\"uptime_ms\":");
    Serial.print(millis());
    Serial.print(",\"ssid\":");
    printJsonString(r.ssid, r.ssid_len);
    Serial.print(",\"bssid\":");
    printBssid(r.bssid);
    Serial.print(",\"channel\":");
    Serial.print(r.channel);
    Serial.print(",\"rssi\":");
    Serial.print(static_cast<int>(r.rssi));
    Serial.print(",\"auth\":\"");
    Serial.print(authName(r.auth));
    Serial.print("\",\"hidden\":");
    Serial.print(r.hidden ? "true" : "false");
    Serial.println("}");
    yield();  // safe here: this is loop() context
  }
  Serial.print("{\"type\":\"scan_complete\",\"sensor\":\"");
  Serial.print(SENSOR_ID);
  Serial.print("\",\"scan_id\":");
  Serial.print(scanId);
  Serial.print(",\"uptime_ms\":");
  Serial.print(millis());
  Serial.print(",\"network_count\":");
  Serial.print(n);
  Serial.print(",\"networks_seen\":");
  Serial.print(apSeen);
  Serial.print(",\"truncated\":");
  Serial.print(apSeen > n ? "true" : "false");
  Serial.print(",\"scan_ms\":");
  Serial.print(lastScanDone - lastScanStart);
  Serial.println("}");
}

void setup() {
  Serial.begin(115200);
  Serial.setDebugOutput(false);
  delay(250);

  // Station mode, radio ON, never associated. Do NOT call WiFi.disconnect(true): the
  // "true" powers the Wi-Fi off (opmode 0) and every scan is then rejected.
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false);
  wifi_station_set_auto_connect(0);
  wifi_station_set_reconnect_policy(false);
  delay(100);

  Serial.println();  // end the chip's boot-ROM noise line so the JSON below starts on its own line
  Serial.print("{\"type\":\"boot\",\"sensor\":\"");
  Serial.print(SENSOR_ID);
  Serial.print("\",\"chip_id\":\"");
  Serial.print(ESP.getChipId(), HEX);
  Serial.print("\",\"core\":\"");
  Serial.print(ESP.getCoreVersion());
  Serial.print("\",\"opmode\":");
  Serial.print(wifi_get_opmode());
  Serial.println("}");

  scanRequested = true;
}

void loop() {
  const uint32_t now = millis();

  if (resultsReady) {
    resultsReady = false;
    lastScanDone = now;
    ++scansOk;
    consecutiveFailures = 0;
    reportResults();
  }

  if (scanFailed) {
    scanFailed = false;
    ++consecutiveFailures;
    emitError("passive_scan_failed");
  }

  if (scanInProgress && now - lastScanStart >= SCAN_TIMEOUT_MS) {
    scanInProgress = false;
    ++consecutiveFailures;
    emitError("scan_timeout");
  }

  if (consecutiveFailures >= MAX_CONSECUTIVE_FAILURES) {
    emitError("restarting_after_scan_failures");
    Serial.flush();
    ESP.restart();
  }

  if (now - lastHeartbeat >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeat = now;
    Serial.print("{\"type\":\"heartbeat\",\"sensor\":\"");
    Serial.print(SENSOR_ID);
    Serial.print("\",\"uptime_ms\":");
    Serial.print(now);
    Serial.print(",\"free_heap\":");
    Serial.print(ESP.getFreeHeap());
    Serial.print(",\"scans_ok\":");
    Serial.print(scansOk);
    Serial.print(",\"scan_failures\":");
    Serial.print(consecutiveFailures);
    Serial.print(",\"last_scan_age_ms\":");
    Serial.print(scansOk ? now - lastScanDone : 0);
    Serial.println("}");
  }

  if (!scanInProgress && !resultsReady &&
      (scanRequested || (now - lastScanStart >= SCAN_INTERVAL_MS))) {
    scanRequested = false;
    startPassiveScan();
  }

  yield();
}
