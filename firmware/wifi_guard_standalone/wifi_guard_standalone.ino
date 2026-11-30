/*
 * Wi-Fi Guard Standalone - ESP8266 passive 2.4 GHz scanner you operate with one button
 *
 * Board: NodeMCU 1.0 (ESP-12E Module), ESP8266 Arduino core 3.x. Power it from any USB charger;
 * no computer or Home Assistant is needed. If a computer IS connected, the results also appear
 * on the serial port (115200 baud, JSON Lines, same fields as the host-connected sketch).
 *
 * Operation
 *   - Press the FLASH button (GPIO0): one passive scan starts.
 *   - LEDs blink fast (4 Hz) while it scans (about 5 seconds).
 *   - When the scan is done both LEDs stay on for 1.5 seconds, then go dark.
 *   - A scan that fails or times out is shown as three quick flashes.
 *   - After power-up: two flashes = ready.
 *   - Pressing the button during a scan is ignored.
 *
 * Do not hold FLASH while the board is being reset or powered up: that starts the firmware-upload
 * mode. Press it only when the LEDs are dark.
 *
 * Defensive scope: passive beacon scan only (WIFI_SCAN_TYPE_PASSIVE). The board never associates,
 * never sends probe requests, deauthentication or any other frame.
 *
 * SDK rule learned the hard way: the scan callback runs in SYS context. It may only copy data;
 * no Serial, no delay(), no yield() (that panics the chip). Printing happens in loop().
 */

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <user_interface.h>
#include <string.h>

static const char *SENSOR_ID = "wifi_guard_sa";

static const uint8_t BUTTON_PIN = 0;                   // FLASH button, LOW when pressed
static const uint8_t LED_PINS[] = {2, 16};             // module LED and board LED: lit when the pin is LOW
static const uint32_t DEBOUNCE_MS = 30;
static const uint32_t MIN_GAP_AFTER_SCAN_MS = 1500;    // presses right after a scan are ignored
static const uint32_t PASSIVE_DWELL_MS = 300;
static const uint32_t SCAN_TIMEOUT_MS = 20000;
static const uint32_t AUTO_SCAN_INTERVAL_MS = 0;       // 0 = scan only when the button is pressed
static const uint8_t MAX_APS = 64;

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
static volatile uint16_t apSeen = 0;
static volatile bool resultsReady = false;
static volatile bool scanFailed = false;
static volatile bool scanInProgress = false;

static uint32_t scanId = 0;
static uint32_t lastScanStart = 0;
static uint32_t lastScanDone = 0;
static uint32_t scansOk = 0;

enum LedMode { LED_IDLE, LED_READY, LED_SCANNING, LED_DONE, LED_FAILED };
static LedMode ledMode = LED_IDLE;
static uint32_t ledModeStart = 0;

static bool buttonStable = false;       // debounced: true while pressed
static bool buttonRaw = false;
static uint32_t buttonChanged = 0;

static void ledWrite(bool on) {
  for (uint8_t i = 0; i < sizeof(LED_PINS); ++i) digitalWrite(LED_PINS[i], on ? LOW : HIGH);
}

static void setLedMode(LedMode mode) {
  ledMode = mode;
  ledModeStart = millis();
}

// Pure function of (mode, time since the mode began): no blocking delays anywhere.
static void updateLed(uint32_t now) {
  const uint32_t t = now - ledModeStart;
  switch (ledMode) {
    case LED_SCANNING:
      ledWrite((t / 125) % 2 == 0);                    // 4 Hz blink
      break;
    case LED_DONE:
      ledWrite(t < 1500);                              // solid for 1.5 s
      if (t >= 1500) ledMode = LED_IDLE;
      break;
    case LED_FAILED:
      ledWrite(t < 1200 && (t / 200) % 2 == 0);        // three quick flashes
      if (t >= 1200) ledMode = LED_IDLE;
      break;
    case LED_READY:
      ledWrite(t < 800 && (t / 200) % 2 == 0);         // two flashes after power-up
      if (t >= 800) ledMode = LED_IDLE;
      break;
    default:
      ledWrite(false);
  }
}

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

// Runs in SDK SYS context: copy only.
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

static void startPassiveScan(const char *trigger) {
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
  Serial.print("{\"type\":\"scan_start\",\"sensor\":\"");
  Serial.print(SENSOR_ID);
  Serial.print("\",\"scan_id\":");
  Serial.print(scanId);
  Serial.print(",\"uptime_ms\":");
  Serial.print(lastScanStart);
  Serial.print(",\"trigger\":\"");
  Serial.print(trigger);
  Serial.println("\"}");
  setLedMode(LED_SCANNING);
  if (!wifi_station_scan(&config, scanDone)) {
    scanInProgress = false;
    emitError("scan_start_rejected");
    setLedMode(LED_FAILED);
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
    updateLed(millis());   // keep the LED pattern running while a long list is printed
    yield();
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

// Debounced press detection: returns true once per press.
static bool buttonPressed(uint32_t now) {
  const bool raw = (digitalRead(BUTTON_PIN) == LOW);
  if (raw != buttonRaw) {
    buttonRaw = raw;
    buttonChanged = now;
  }
  if (now - buttonChanged >= DEBOUNCE_MS && raw != buttonStable) {
    buttonStable = raw;
    return buttonStable;     // only the press, not the release
  }
  return false;
}

void setup() {
  Serial.begin(115200);
  Serial.setDebugOutput(false);
  for (uint8_t i = 0; i < sizeof(LED_PINS); ++i) pinMode(LED_PINS[i], OUTPUT);
  ledWrite(false);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  delay(250);

  // Station mode, radio ON, never associated. Do NOT call WiFi.disconnect(true): it powers the radio off.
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
  Serial.print(",\"mode\":\"");
  Serial.print(AUTO_SCAN_INTERVAL_MS ? "timer+button" : "button");
  Serial.println("\"}");

  buttonRaw = buttonStable = (digitalRead(BUTTON_PIN) == LOW);
  buttonChanged = millis();
  setLedMode(LED_READY);
}

void loop() {
  const uint32_t now = millis();

  if (resultsReady) {
    resultsReady = false;
    lastScanDone = now;
    ++scansOk;
    reportResults();
    setLedMode(LED_DONE);
  }

  if (scanFailed) {
    scanFailed = false;
    emitError("passive_scan_failed");
    setLedMode(LED_FAILED);
  }

  if (scanInProgress && now - lastScanStart >= SCAN_TIMEOUT_MS) {
    scanInProgress = false;
    emitError("scan_timeout");
    setLedMode(LED_FAILED);
  }

  const bool pressed = buttonPressed(now);
  const bool timerDue = AUTO_SCAN_INTERVAL_MS && (now - lastScanStart >= AUTO_SCAN_INTERVAL_MS);
  const bool settled = (scansOk == 0) || (now - lastScanDone >= MIN_GAP_AFTER_SCAN_MS);
  if (!scanInProgress && !resultsReady && settled && (pressed || timerDue)) {
    startPassiveScan(pressed ? "button" : "timer");
  } else if (pressed) {
    Serial.println("{\"type\":\"info\",\"message\":\"button_ignored_busy\"}");
  }

  updateLed(now);
  yield();
}
