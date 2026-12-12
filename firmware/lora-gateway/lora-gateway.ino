// Metanoia LoRa-to-MQTT Gateway
// Target: ESP32-WROOM-32 + RA-02 (SX1278, 433 MHz)
//
// Receives validated JSON packets from the Metanoia sensor node over LoRa,
// attaches LoRa.packetRssi() into `rssi`, and publishes to MQTT:
//   - State topic:        metanoia/<device_id>/state
//   - Availability topic: metanoia/<device_id>/status  (online / offline via LWT)
//   - HA Auto-Discovery:  homeassistant/sensor/metanoia_<metric>/config
//
// Active fields (no turbidity sensor / SEN0189 is present):
//   device_id, ph, tds_ppm, water_temp_c, air_temp_c,
//   humidity_pct, bacteria_status, confidence, rssi

#include <Arduino.h>
#include <SPI.h>
#include <LoRa.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <esp_idf_version.h>
#include <esp_task_wdt.h>
#include <math.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>

#if __has_include("config.h")
#include "config.h"
#else
#include "config.h.example"
#pragma message("config.h not found; using config.h.example placeholders. Copy config.h.example to config.h before flashing.")
#endif

// ===== Limits & Buffer Sizes =====
static constexpr size_t MAX_LORA_PAYLOAD_LEN   = 512;
static constexpr size_t MAX_DEVICE_ID_LEN      = 48;
static constexpr size_t MQTT_PACKET_BUF_SIZE   = 1024;
static constexpr size_t STATE_JSON_BUF_SIZE    = 512;
static constexpr size_t DISCOVERY_JSON_BUF_SIZE = 768;
static constexpr int    MAX_LORA_INIT_ATTEMPTS = 15;

// ===== Clients & State =====
static WiFiClient wifiClient;
static PubSubClient mqtt(wifiClient);

static char mqttClientId[40] = {0};
static char activeDeviceId[MAX_DEVICE_ID_LEN + 1] = {0};
static bool discoveryPublished = false;
static bool wifiWasConnected = false;
static unsigned long lastWifiAttemptMs = 0;
static unsigned long lastMqttAttemptMs = 0;

// ===== Home Assistant Discovery Specification =====
struct DiscoverySensorSpec {
  const char* metric;
  const char* name;
  const char* unit;
  const char* deviceClass;
  const char* stateClass;
  const char* icon;
  const char* entityCategory;
  int8_t      suggestedPrecision;  // -1 to omit
  const char* valueTemplate;
};

static const DiscoverySensorSpec kDiscoverySensors[] = {
  {
    "ph",
    "Metanoia pH",
    "pH",
    nullptr,
    "measurement",
    "mdi:ph",
    nullptr,
    2,
    "{{ value_json.ph }}"
  },
  {
    "tds_ppm",
    "Metanoia TDS",
    "ppm",
    nullptr,
    "measurement",
    "mdi:water-opacity",
    nullptr,
    0,
    "{{ value_json.tds_ppm }}"
  },
  {
    "water_temp_c",
    "Metanoia Water Temperature",
    "\xC2\xB0" "C",
    "temperature",
    "measurement",
    nullptr,
    nullptr,
    1,
    "{{ value_json.water_temp_c }}"
  },
  {
    "air_temp_c",
    "Metanoia Air Temperature",
    "\xC2\xB0" "C",
    "temperature",
    "measurement",
    nullptr,
    nullptr,
    1,
    "{{ value_json.air_temp_c }}"
  },
  {
    "humidity_pct",
    "Metanoia Humidity",
    "%",
    "humidity",
    "measurement",
    nullptr,
    nullptr,
    1,
    "{{ value_json.humidity_pct }}"
  },
  {
    "bacteria_status",
    "Metanoia Bacteria Status",
    nullptr,
    nullptr,
    nullptr,
    "mdi:bacteria",
    nullptr,
    -1,
    "{{ value_json.bacteria_status | lower }}"
  },
  {
    "confidence",
    "Metanoia Confidence",
    "%",
    nullptr,
    "measurement",
    "mdi:percent",
    nullptr,
    1,
    "{{ value_json.confidence }}"
  },
  {
    "rssi",
    "Metanoia LoRa RSSI",
    "dBm",
    "signal_strength",
    "measurement",
    nullptr,
    "diagnostic",
    0,
    "{{ value_json.rssi }}"
  }
};

// ===== Hardware Watchdog =====
static void initWatchdog() {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
  const esp_task_wdt_config_t wdtConfig = {
    .timeout_ms = static_cast<uint32_t>(WDT_TIMEOUT_SEC) * 1000UL,
    .idle_core_mask = 0,
    .trigger_panic = true
  };
  esp_err_t err = esp_task_wdt_reconfigure(&wdtConfig);
  if (err == ESP_ERR_INVALID_STATE) {
    err = esp_task_wdt_init(&wdtConfig);
  }
  if (err != ESP_OK) {
    Serial.printf("# WDT init/reconfigure warning: %d\n", static_cast<int>(err));
  }
  if (esp_task_wdt_status(nullptr) == ESP_ERR_NOT_FOUND) {
    esp_task_wdt_add(nullptr);
  }
#else
  esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
  esp_task_wdt_add(nullptr);
#endif
  Serial.printf("# Watchdog enabled (%d s timeout)\n", WDT_TIMEOUT_SEC);
}

static inline void feedWatchdog() {
  esp_task_wdt_reset();
}

// ===== Topic & ID Helpers =====
static void buildStateTopic(char* out, size_t outSize, const char* deviceId) {
  snprintf(out, outSize, "%s/%s/state", MQTT_TOPIC_PREFIX, deviceId);
}

static void buildStatusTopic(char* out, size_t outSize, const char* deviceId) {
  snprintf(out, outSize, "%s/%s/status", MQTT_TOPIC_PREFIX, deviceId);
}

static void sanitizeForId(char* out, size_t outSize, const char* deviceId) {
  size_t i = 0;
  for (; deviceId[i] != '\0' && i + 1 < outSize; ++i) {
    const char c = deviceId[i];
    out[i] = (isalnum(static_cast<unsigned char>(c)) || c == '_') ? static_cast<char>(tolower(static_cast<unsigned char>(c))) : '_';
  }
  out[i] = '\0';
}

static bool isValidDeviceId(const char* id) {
  if (id == nullptr) return false;
  const size_t len = strlen(id);
  if (len == 0 || len > MAX_DEVICE_ID_LEN) return false;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(id[i]);
    if (!(isalnum(c) || c == '-' || c == '_')) {
      return false;
    }
  }
  return true;
}

static bool normalizeBacteriaStatus(const char* raw, const char** normalizedOut) {
  if (raw == nullptr) return false;
  if (strcasecmp(raw, "safe") == 0) {
    *normalizedOut = "safe";
    return true;
  }
  if (strcasecmp(raw, "unsafe") == 0) {
    *normalizedOut = "unsafe";
    return true;
  }
  return false;
}

static bool extractValidatedNumber(const JsonObjectConst& obj,
                                   const char* key,
                                   double minVal,
                                   double maxVal,
                                   double& outVal) {
  const JsonVariantConst val = obj[key];
  if (!val.is<double>()) {
    return false;
  }
  const double num = val.as<double>();
  if (!isfinite(num) || num < minVal || num > maxVal) {
    return false;
  }
  outVal = num;
  return true;
}

// ===== Home Assistant Auto-Discovery =====
static bool publishDiscoverySensor(const char* deviceId,
                                   const char* sanitizedId,
                                   const char* stateTopic,
                                   const char* availTopic,
                                   const DiscoverySensorSpec& spec) {
  char discoveryTopic[128];
  snprintf(discoveryTopic, sizeof(discoveryTopic), "%s/sensor/metanoia_%s/config",
           HA_DISCOVERY_PREFIX, spec.metric);

  char uniqueId[96];
  snprintf(uniqueId, sizeof(uniqueId), "%s_%s", sanitizedId, spec.metric);

  char deviceName[80];
  snprintf(deviceName, sizeof(deviceName), "Metanoia Water Node (%s)", deviceId);

#if ARDUINOJSON_VERSION_MAJOR >= 7
  JsonDocument doc;
#else
  StaticJsonDocument<DISCOVERY_JSON_BUF_SIZE> doc;
#endif

  doc["name"] = spec.name;
  doc["unique_id"] = uniqueId;
  doc["state_topic"] = stateTopic;
  doc["availability_topic"] = availTopic;
  doc["payload_available"] = "online";
  doc["payload_not_available"] = "offline";
  doc["value_template"] = spec.valueTemplate;
  doc["expire_after"] = HA_EXPIRE_AFTER_SEC;

  if (spec.unit != nullptr) {
    doc["unit_of_measurement"] = spec.unit;
  }
  if (spec.deviceClass != nullptr) {
    doc["device_class"] = spec.deviceClass;
  }
  if (spec.stateClass != nullptr) {
    doc["state_class"] = spec.stateClass;
  }
  if (spec.icon != nullptr) {
    doc["icon"] = spec.icon;
  }
  if (spec.entityCategory != nullptr) {
    doc["entity_category"] = spec.entityCategory;
  }
  if (spec.suggestedPrecision >= 0) {
    doc["suggested_display_precision"] = spec.suggestedPrecision;
  }

#if ARDUINOJSON_VERSION_MAJOR >= 7
  JsonObject device = doc["device"].to<JsonObject>();
  JsonArray ids = device["identifiers"].to<JsonArray>();
#else
  JsonObject device = doc.createNestedObject("device");
  JsonArray ids = device.createNestedArray("identifiers");
#endif
  ids.add(deviceId);
  device["name"] = deviceName;
  device["manufacturer"] = "Metanoia";
  device["model"] = "ESP32-S3 + RA-02";

  char payload[DISCOVERY_JSON_BUF_SIZE];
  const size_t written = serializeJson(doc, payload, sizeof(payload));
  if (written == 0 || written >= sizeof(payload)) {
    Serial.printf("# HA discovery serialization overflow for %s\n", spec.metric);
    return false;
  }

  const bool ok = mqtt.publish(discoveryTopic, payload, true);
  if (!ok) {
    Serial.printf("# HA discovery publish failed for %s\n", discoveryTopic);
  }
  return ok;
}

static void publishHomeAssistantDiscovery(const char* deviceId) {
  char stateTopic[96];
  char availTopic[96];
  char sanitizedId[MAX_DEVICE_ID_LEN + 1];

  buildStateTopic(stateTopic, sizeof(stateTopic), deviceId);
  buildStatusTopic(availTopic, sizeof(availTopic), deviceId);
  sanitizeForId(sanitizedId, sizeof(sanitizedId), deviceId);

  bool allOk = true;
  const size_t count = sizeof(kDiscoverySensors) / sizeof(kDiscoverySensors[0]);
  for (size_t i = 0; i < count; ++i) {
    feedWatchdog();
    if (!publishDiscoverySensor(deviceId, sanitizedId, stateTopic, availTopic, kDiscoverySensors[i])) {
      allOk = false;
    }
    mqtt.loop();
  }

  if (allOk) {
    strncpy(activeDeviceId, deviceId, MAX_DEVICE_ID_LEN);
    activeDeviceId[MAX_DEVICE_ID_LEN] = '\0';
    discoveryPublished = true;
    Serial.printf("# HA discovery published (%u entities) for %s\n",
                  static_cast<unsigned>(count), deviceId);
  }
}

// ===== Wi-Fi & MQTT Non-Blocking Reconnect =====
static void initWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(false);
  Serial.printf("# WiFi: connecting to %s\n", WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lastWifiAttemptMs = millis();

  // Brief non-fatal boot wait so typical connections settle before entering loop()
  const unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < 10000UL) {
    feedWatchdog();
    delay(250);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    wifiWasConnected = true;
    Serial.print("# WiFi: connected | IP=");
    Serial.println(WiFi.localIP());
  } else {
    wifiWasConnected = false;
    Serial.println("# WiFi: initial connect pending; will retry in loop");
  }
}

static bool ensureWifiConnected() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiWasConnected) {
      wifiWasConnected = true;
      Serial.print("# WiFi: connected | IP=");
      Serial.println(WiFi.localIP());
    }
    return true;
  }

  if (wifiWasConnected) {
    wifiWasConnected = false;
    Serial.println("# WiFi: disconnected");
  }

  const unsigned long now = millis();
  if ((now - lastWifiAttemptMs) >= WIFI_RETRY_INTERVAL_MS) {
    lastWifiAttemptMs = now;
    Serial.printf("# WiFi: reconnecting to %s...\n", WIFI_SSID);
    WiFi.disconnect(false, false);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
  return false;
}

static void initMqtt() {
  const uint64_t chipId = ESP.getEfuseMac();
  snprintf(mqttClientId, sizeof(mqttClientId), "%s%08lx",
           MQTT_CLIENT_ID_PREFIX, static_cast<unsigned long>(chipId & 0xFFFFFFFFULL));

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(MQTT_PACKET_BUF_SIZE);
  mqtt.setSocketTimeout(5);
  mqtt.setKeepAlive(30);
}

static bool ensureMqttConnected() {
  if (mqtt.connected()) {
    return true;
  }

  const unsigned long now = millis();
  if (lastMqttAttemptMs != 0 && (now - lastMqttAttemptMs) < MQTT_RETRY_INTERVAL_MS) {
    return false;
  }
  lastMqttAttemptMs = now;
  discoveryPublished = false;

  const char* lwtDevice = (activeDeviceId[0] != '\0') ? activeDeviceId : DEFAULT_DEVICE_ID;
  char lwtTopic[96];
  buildStatusTopic(lwtTopic, sizeof(lwtTopic), lwtDevice);

  Serial.printf("# MQTT: connecting to %s:%d as %s...\n", MQTT_HOST, MQTT_PORT, mqttClientId);
  feedWatchdog();

  bool connected = false;
  if (strlen(MQTT_USERNAME) > 0) {
    connected = mqtt.connect(mqttClientId, MQTT_USERNAME, MQTT_PASSWORD, lwtTopic, 1, true, "offline");
  } else {
    connected = mqtt.connect(mqttClientId, lwtTopic, 1, true, "offline");
  }

  if (!connected) {
    Serial.printf("# MQTT: connect failed (rc=%d)\n", mqtt.state());
    return false;
  }

  Serial.println("# MQTT: connected");
  mqtt.publish(lwtTopic, "online", true);
  publishHomeAssistantDiscovery(lwtDevice);
  return true;
}

// ===== LoRa Initialization & Packet Handling =====
static void initLoRa() {
  SPI.begin(LORA_SCK, LORA_MISO, LORA_MOSI, LORA_SS);
  LoRa.setPins(LORA_SS, LORA_RST, LORA_DIO0);

  int attempts = 0;
  while (!LoRa.begin(RADIO_FREQ)) {
    attempts++;
    Serial.printf("# LoRa: init failed (attempt %d/%d)\n", attempts, MAX_LORA_INIT_ATTEMPTS);
    feedWatchdog();
    delay(1000);
    if (attempts >= MAX_LORA_INIT_ATTEMPTS) {
      Serial.println("# LoRa: radio unreachable; restarting ESP32");
      Serial.flush();
      ESP.restart();
    }
  }

  LoRa.setSignalBandwidth(RADIO_BW);
  LoRa.setSpreadingFactor(RADIO_SF);
  LoRa.setCodingRate4(RADIO_CR);
  LoRa.setSyncWord(RADIO_SYNC_WORD);
  LoRa.enableCrc();

  Serial.println("# LoRa: init OK");
  Serial.printf("# Radio: %.1f MHz | BW=%.0f kHz | SF=%d | CR=4/%d | Sync=0x%02X | CRC=ON\n",
                RADIO_FREQ / 1e6, RADIO_BW / 1e3, RADIO_SF, RADIO_CR, RADIO_SYNC_WORD);
}

static void handleLoraPacket(int packetSize) {
  if (packetSize <= 0) {
    return;
  }

  if (static_cast<size_t>(packetSize) > MAX_LORA_PAYLOAD_LEN) {
    while (LoRa.available()) {
      LoRa.read();
    }
    Serial.printf("# Malformed LoRa packet ignored: oversized (%d bytes)\n", packetSize);
    return;
  }

  char rawBuf[MAX_LORA_PAYLOAD_LEN + 1];
  size_t len = 0;
  while (LoRa.available() && len < MAX_LORA_PAYLOAD_LEN) {
    rawBuf[len++] = static_cast<char>(LoRa.read());
  }
  while (LoRa.available()) {
    LoRa.read();
  }
  rawBuf[len] = '\0';

  // Trim trailing whitespace/CR/LF
  while (len > 0 && (rawBuf[len - 1] == '\n' || rawBuf[len - 1] == '\r' ||
                     rawBuf[len - 1] == ' '  || rawBuf[len - 1] == '\t')) {
    rawBuf[--len] = '\0';
  }

  // Advance past leading whitespace
  const char* jsonStart = rawBuf;
  while (*jsonStart == ' ' || *jsonStart == '\t') {
    ++jsonStart;
  }

  if (*jsonStart != '{') {
    Serial.println("# Malformed LoRa packet ignored: payload is not a JSON object");
    return;
  }

  const int rssi = LoRa.packetRssi();
  const float snr = LoRa.packetSnr();

#if ARDUINOJSON_VERSION_MAJOR >= 7
  JsonDocument inDoc;
#else
  StaticJsonDocument<STATE_JSON_BUF_SIZE> inDoc;
#endif

  const DeserializationError err = deserializeJson(inDoc, jsonStart);
  if (err || !inDoc.is<JsonObject>()) {
    Serial.printf("# Malformed LoRa JSON ignored: %s\n", err.c_str());
    return;
  }

  const JsonObjectConst root = inDoc.as<JsonObjectConst>();
  if (!root["device_id"].is<const char*>()) {
    Serial.println("# Malformed LoRa packet ignored: invalid or missing device_id");
    return;
  }
  const char* deviceId = root["device_id"].as<const char*>();
  if (!isValidDeviceId(deviceId)) {
    Serial.println("# Malformed LoRa packet ignored: invalid or missing device_id");
    return;
  }

  double ph = 0.0;
  double tdsPpm = 0.0;
  double waterTempC = 0.0;
  double airTempC = 0.0;
  double humidityPct = 0.0;
  double confidence = 0.0;

  if (!extractValidatedNumber(root, "ph", 0.0, 14.0, ph) ||
      !extractValidatedNumber(root, "tds_ppm", 0.0, 50000.0, tdsPpm) ||
      !extractValidatedNumber(root, "water_temp_c", -55.0, 125.0, waterTempC) ||
      !extractValidatedNumber(root, "air_temp_c", -40.0, 125.0, airTempC) ||
      !extractValidatedNumber(root, "humidity_pct", 0.0, 100.0, humidityPct) ||
      !extractValidatedNumber(root, "confidence", 0.0, 100.0, confidence)) {
    Serial.println("# Malformed LoRa packet ignored: missing or out-of-range numeric field");
    return;
  }

  if (!root["bacteria_status"].is<const char*>()) {
    Serial.println("# Malformed LoRa packet ignored: invalid bacteria_status");
    return;
  }
  const char* rawStatus = root["bacteria_status"].as<const char*>();
  const char* bacteriaStatus = nullptr;
  if (!normalizeBacteriaStatus(rawStatus, &bacteriaStatus)) {
    Serial.println("# Malformed LoRa packet ignored: invalid bacteria_status");
    return;
  }

  // Build strict outbound JSON payload (never includes turbidity)
#if ARDUINOJSON_VERSION_MAJOR >= 7
  JsonDocument outDoc;
#else
  StaticJsonDocument<STATE_JSON_BUF_SIZE> outDoc;
#endif

  outDoc["device_id"] = deviceId;
  outDoc["ph"] = ph;
  outDoc["tds_ppm"] = tdsPpm;
  outDoc["water_temp_c"] = waterTempC;
  outDoc["air_temp_c"] = airTempC;
  outDoc["humidity_pct"] = humidityPct;
  outDoc["bacteria_status"] = bacteriaStatus;
  outDoc["confidence"] = confidence;
  outDoc["rssi"] = rssi;

  char outJson[STATE_JSON_BUF_SIZE];
  const size_t outLen = serializeJson(outDoc, outJson, sizeof(outJson));
  if (outLen == 0 || outLen >= sizeof(outJson)) {
    Serial.println("# Error: outbound JSON serialization overflow");
    return;
  }

  Serial.println(outJson);
  Serial.printf("# LoRa RX | device=%s | RSSI=%d dBm | SNR=%.1f dB\n", deviceId, rssi, snr);

  if (!mqtt.connected()) {
    Serial.println("# MQTT offline; packet logged locally only");
    return;
  }

  char stateTopic[96];
  char statusTopic[96];
  buildStateTopic(stateTopic, sizeof(stateTopic), deviceId);
  buildStatusTopic(statusTopic, sizeof(statusTopic), deviceId);

  if (!discoveryPublished || strcmp(activeDeviceId, deviceId) != 0) {
    mqtt.publish(statusTopic, "online", true);
    publishHomeAssistantDiscovery(deviceId);
  }

  if (!mqtt.publish(stateTopic, outJson, false)) {
    Serial.printf("# MQTT: publish failed to %s\n", stateTopic);
  } else {
    Serial.printf("# MQTT: published %u bytes to %s\n",
                  static_cast<unsigned>(outLen), stateTopic);
  }
}

// ===== Arduino Entry Points =====
void setup() {
  Serial.begin(115200);
  const unsigned long serialWaitStart = millis();
  while (!Serial && (millis() - serialWaitStart) < 2000UL) {
    ;
  }

  Serial.println("# Metanoia LoRa-to-MQTT Gateway booting...");

  initWatchdog();
  initLoRa();
  initMqtt();
  initWifi();
}

void loop() {
  feedWatchdog();

  if (ensureWifiConnected()) {
    if (ensureMqttConnected()) {
      mqtt.loop();
    }
  }

  const int packetSize = LoRa.parsePacket();
  if (packetSize > 0) {
    handleLoraPacket(packetSize);
  }

  delay(2);
}
